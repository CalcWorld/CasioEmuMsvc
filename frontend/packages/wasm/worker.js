import { encode, decode } from '@msgpack/msgpack'

let core, fs, active, lcd
const models=new Map()
const sync=populate=>new Promise((resolve,reject)=>fs.syncfs(populate,error=>error?reject(error):resolve()))
function command(...args){
  const result=decode(core.exchange(0,encode(args)))
  if(result.error)throw Error(result.error)
  return result
}

function inspect(id){
  const path='/models/'+id
  const model=command('inspect',path)
  const label=path+'/.folder'
  model.folder=fs.analyzePath(label).exists?fs.readFile(label,{encoding:'utf8'}):model.name
  models.set(id,{...model,id,panelRevision:id})
}

function refresh(){
  for(const id of fs.readdir('/models')){
    if(id.startsWith('.'))continue
    try{inspect(id)}catch(error){console.warn(id,error)}
  }
}

async function importModel(files){
  const id=crypto.getRandomValues(new Uint32Array(2)).join('-')
  const root='/models/'+id
  try{
    await writeModel(root,files)
    inspect(id)
    await sync(false)
  }catch(error){
    models.delete(id)
    if(fs.analyzePath(root).exists)removeTree(root)
    throw error
  }
}

function removeTree(path){
  const mode=fs.lstat(path).mode
  if(!fs.isDir(mode))return fs.unlink(path)
  for(const name of fs.readdir(path))if(name!=='.' && name!=='..')removeTree(path+'/'+name)
  fs.rmdir(path)
}

async function writeModel(root,files){
  fs.mkdir(root)
  const folder=files[0].webkitRelativePath.split('/')[0]
  for(const file of files){
    const parts=file.webkitRelativePath?file.webkitRelativePath.split('/').slice(1):[file.name]
    if(parts.some(part=>!part || part==='.' || part==='..' || part.includes('\\')))throw Error('Invalid filename')
    const path=root+'/'+parts.join('/')
    fs.mkdirTree(path.slice(0,path.lastIndexOf('/')))
    fs.writeFile(path,new Uint8Array(await file.arrayBuffer()))
  }
  if(folder)fs.writeFile(root+'/.folder',folder)
}

async function save(){
  if(!active)return
  command('save')
  await sync(false)
}
async function stop(id){
  if(!active || id!==active)return
  await save()
  core._casioemu_core_shutdown()
  active=null
}
async function launch(id){
  if(active===id)return
  if(!models.has(id))throw Error('Unknown model')
  if(active)throw Error("instance-limit")
  const path='/models/'+id
  command('load',path)
  active=id
  core._casioemu_core_set_lcd_ghosting(+lcd.ghosting)
  core._casioemu_core_start()
}

const operations={
  async init(url,settings){
    lcd=settings
    self.importScripts(url)
    core=await self.CasioEmuCoreModule({locateFile:file=>new URL(file,url).href})
    fs=core.FS
    fs.mkdirTree('/models')
    fs.mount(core.IDBFS,{},'/models')
    await sync(true)
    refresh()
    setInterval(()=>enqueue(save),15000)
  },
  list:()=>Array.from(models.values(),model=>({...model,state:model.id===active?'running':'off',
    instanceId:model.id===active?active:null,activePresentation:null})),
  panel(id){
    const file=models.get(id).panel
    return new Blob([fs.readFile('/models/'+id+'/'+file)],{type:/\.svg$/i.test(file)?'image/svg+xml':'image/png'})
  },
  settings(value){lcd=value;if(active)core._casioemu_core_set_lcd_ghosting(+lcd.ghosting)},
  refresh,import:importModel,launch,stop,save,
  exchange:(channel,packet)=>core.exchange(channel,packet)
}

// Serialize filesystem transactions with instance changes.
let queue=Promise.resolve()
function enqueue(fn){
  const next=queue.then(fn)
  queue=next.catch(console.error)
  return next
}
self.onmessage=({data:{op,args,id}})=>{
  enqueue(()=>operations[op](...args)).then(result=>{
    self.postMessage({id,result},result instanceof Uint8Array?[result.buffer]:[])
  },error=>self.postMessage({id,error:error.message||String(error)}))
}
