import { encode, decode } from '@msgpack/msgpack'

let core, fs, active, lcd
const models=new Map()
// Each mount is a separate IndexedDB database. Never flush all mounts from
// the launcher: the running windows may have newer RAM or snapshots.
const library=id=>'/library/'+id
function mount(path){
  fs.mkdirTree(path)
  fs.mount(core.IDBFS,{},path)
}
function sync(path,populate){
  const volume=fs.lookupPath(path).node.mount
  return new Promise((resolve,reject)=>volume.type.syncfs(volume,populate,error=>error?reject(error):resolve()))
}
const names=path=>fs.readdir(path).filter(name=>name!=='.' && name!=='..')
function copyTree(from,to){
  for(const file of names(from)){
    const source=from+'/'+file,target=to+'/'+file
    if(fs.isDir(fs.lstat(source).mode)){
      fs.mkdir(target)
      copyTree(source,target)
    }else fs.writeFile(target,fs.readFile(source))
  }
}
async function openModel(id,launcher){
  if(!/^\d+-\d+$/.test(id))throw Error('Invalid model ID')
  const path=library(id)
  mount(path)
  await sync(path,true)
  if(launcher && !names(path).length){
    // Older builds kept the actual files in the index. Leave the old copy intact.
    copyTree('/models/'+id,path)
    inspect(id)
    await sync(path,false)
  }else{
    const cached=fs.analyzePath(path+'/config.bin').exists
    inspect(id)
    if(launcher && !cached)await sync(path,false)
  }
}
function command(...args){
  const result=decode(core.exchange(0,encode(args)))
  if(result.error)throw Object.assign(Error(result.error),result)
  return result
}

function inspect(id){
  const path=library(id)
  const model=command('inspect',path)
  const index='/models/'+id+'/.folder'
  const label=fs.analyzePath(index).exists?index:path+'/.folder'
  model.folder=(fs.analyzePath(label).exists && fs.isFile(fs.stat(label).mode) && fs.readFile(label,{encoding:'utf8'})) || model.name || id
  models.set(id,{...model,id,panelRevision:id})
}

function refresh(){
  for(const id of models.keys()){
    try{inspect(id)}catch(error){console.warn(id,error)}
  }
}

async function importModel(files,packageInfo){
  const id=crypto.getRandomValues(new Uint32Array(2)).join('-')
  const root=library(id)
  mount(root)
  try{
    let folder
    if(packageInfo){
      const {name,password,bytes}=packageInfo
      fs.writeFile('/tmp/import.package',bytes)
      try{
        folder=command('library','import',name,password)
        copyTree('/tmp/'+folder,root)
      }finally{
        fs.unlink('/tmp/import.package')
        if(folder)removeTree('/tmp/'+folder)
      }
    }else{
      await writeModel(root,files)
      folder=files[0].webkitRelativePath.split('/')[0]
    }
    fs.mkdir('/models/'+id)
    // Keep launcher metadata separate from the imported files.
    fs.writeFile('/models/'+id+'/.folder',folder||'')
    inspect(id)
    if(!folder)fs.writeFile('/models/'+id+'/.folder',models.get(id).folder)
    await sync(root,false)
    await sync('/models',false)
  }catch(error){
    models.delete(id)
    fs.unmount(root)
    fs.rmdir(root)
    if(fs.analyzePath('/models/'+id).exists)removeTree('/models/'+id)
    throw error
  }
}

async function writeModel(root,files){
  for(const file of files){
    const parts=file.webkitRelativePath?file.webkitRelativePath.split('/').slice(1):[file.name]
    if(parts.some(part=>!part || part==='.' || part==='..' || part.includes('\\')))throw Error('Invalid filename')
    const path=root+'/'+parts.join('/')
    fs.mkdirTree(path.slice(0,path.lastIndexOf('/')))
    fs.writeFile(path,new Uint8Array(await file.arrayBuffer()))
  }
}

function removeTree(path){
  for(const name of names(path)){
    const child=path+'/'+name
    if(fs.isDir(fs.lstat(child).mode))removeTree(child)
    else fs.unlink(child)
  }
  fs.rmdir(path)
}

async function remove(id){
  if(!models.has(id))throw Error('not-found')
  if(active===id)throw Error('running')
  const path=library(id)
  // Retire the index entry first so an old import cannot be migrated again.
  removeTree('/models/'+id)
  await sync('/models',false)
  models.delete(id)
  fs.unmount(path)
  fs.rmdir(path)
  core.IDBFS.dbs[path]?.close()
  delete core.IDBFS.dbs[path]
  await new Promise((resolve,reject)=>{
    const request=indexedDB.deleteDatabase(path)
    request.onsuccess=resolve
    request.onerror=()=>reject(request.error)
  })
}

async function manage(id,action,value){
  if(!models.has(id))throw Error('not-found')
  const path=library(id)
  if(!active)await sync(path,true)
  if(action==='refresh'){
    inspect(id)
    return
  }
  if(action==='export')return command('library','export',path,value)
  let result
  if(action==='save'){
    fs.writeFile('/tmp/editor.json',value)
    try{result=command('library','save',path)}
    finally{fs.unlink('/tmp/editor.json')}
    await sync(path,false)
    inspect(id)
  }else result=command('library','editor',path)
  result.folder=models.get(id).folder
  result.panelRevision=id
  return result
}

async function save(){
  if(!active)return
  command('save')
  await sync(library(active),false)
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
  const path=library(id)
  command('load',path)
  active=id
  core._casioemu_core_set_lcd_ghosting(+lcd.ghosting)
  core._casioemu_core_start()
}

const operations={
  async init(url,settings,id){
    lcd=settings
    self.importScripts(url)
    core=await self.CasioEmuCoreModule({locateFile:file=>new URL(file,url).href})
    fs=core.FS
    if(id){
      await openModel(id,false)
      setInterval(()=>enqueue(save).catch(console.error),15000)
    }else{
      mount('/models')
      await sync('/models',true)
      for(const key of names('/models')){
        try{await openModel(key,true)}catch(error){console.warn(key,error)}
      }
    }
  },
  startup:()=>command('library','startup',''),
  list:()=>Array.from(models.values(),model=>({...model,state:model.id===active?'running':'off',
    instanceId:model.id===active?active:null,activePresentation:null})),
  panel(id){
    const file=models.get(id).panel
    return new Blob([fs.readFile(library(id)+'/'+file)],{type:/\.svg$/i.test(file)?'image/svg+xml':'image/png'})
  },
  settings(value){lcd=value;if(active)core._casioemu_core_set_lcd_ghosting(+lcd.ghosting)},
  refresh,import:importModel,launch,stop,save,manage,remove,
  exchange:(channel,packet)=>core.exchange(channel,packet)
}

// Serialize filesystem transactions with instance changes.
let queue=Promise.resolve()
function enqueue(fn){
  const next=queue.then(fn)
  queue=next.catch(()=>{})
  return next
}
self.onmessage=({data:{op,args,id}})=>{
  enqueue(()=>operations[op](...args)).then(result=>{
    self.postMessage({id,result},result instanceof Uint8Array?[result.buffer]:[])
  },error=>self.postMessage({id,error:error.message||String(error),status:error.status,field:error.field,detail:error.detail}))
}
