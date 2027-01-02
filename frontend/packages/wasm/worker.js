import { encode, decode } from '@msgpack/msgpack'
import { maxModelBytes } from '../sdk/packageHeader'

let core, fs, active, lcd, lcdMaxBytes, launcher
const models=new Map()
// Each mount is a separate IndexedDB database. Never flush all mounts from
// the launcher: the running windows may have newer RAM or snapshots.
const library=id=>'/library/'+id
const cache=id=>'/models/.catalog/'+id
function release(path){
  fs.unmount(path)
  fs.rmdir(path)
  core.IDBFS.dbs[path]?.close()
  delete core.IDBFS.dbs[path]
}
// Once the index is retired, deletion may finish after another tab closes.
// A blocked delete cannot be cancelled and must not hold the operation queue.
function discard(path){
  try{
    const request=indexedDB.deleteDatabase(path)
    request.onblocked=()=>console.warn('Waiting for database connections to close',path)
    request.onerror=()=>console.error(path,request.error)
  }catch(error){console.error(path,error)}
}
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
async function openModel(id){
  const path=library(id)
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

// The editor and popup preview need the original sprite sheet and coordinates.
function cacheModel(id){
  const model=models.get(id)
  fs.mkdirTree(cache(id))
  fs.writeFile(cache(id)+'/panel',fs.readFile(library(id)+'/'+model.panel))
  fs.writeFile(cache(id)+'/entry.json',JSON.stringify(model))
}
function readCache(id){
  if(!fs.analyzePath(cache(id)+'/panel').exists)return false
  try{
    const model=JSON.parse(fs.readFile(cache(id)+'/entry.json',{encoding:'utf8'}))
    if(model.id!==id || !model.panel)return false
    // Existing IndexedDB catalog entries predate the presentation flag.
    model.panelSvg ??= /\.svg$/i.test(model.panel)
    models.set(id,model)
    return true
  }catch{return false}
}
async function refresh(initial=false){
  let changed=false
  for(const id of names('/models')){
    if(!/^\d+-\d+$/.test(id) || (initial && readCache(id)))continue
    const path=library(id)
    mount(path)
    try{
      await openModel(id)
      cacheModel(id)
      changed=true
    }catch(error){
      if(initial)models.delete(id)
      console.warn(id,error)
    }
    finally{release(path)}
  }
  // A full storage quota must not prevent opening an existing library.
  if(changed)await sync('/models',false).catch(error=>console.warn('Catalog cache',error))
}
function removeIndex(id){
  for(const path of ['/models/'+id,cache(id)]){
    if(fs.analyzePath(path).exists)removeTree(path)
  }
}

async function importModel(files,packageInfo,manifest,clone){
  const size=clone?0:packageInfo?packageInfo.bytes.byteLength:files.reduce((sum,file)=>sum+file.size,0)
  if(size>maxModelBytes)throw Error('Model too large')
  const id=crypto.getRandomValues(new Uint32Array(2)).join('-')
  const root=library(id)
  let writing=false
  mount(root)
  try{
    let folder
    if(clone){
      const {id:source,options}=clone
      if(!models.has(source))throw Error('not-found')
      folder=options.folder
      if([...models.values()].some(m=>m.folder.toLowerCase()===folder.toLowerCase()))throw Error('name-collision')
      const path=library(source)
      mount(path)
      try{
        await sync(path,true)
        command('library','clone',path,root,options)
      }finally{release(path)}
    }else if(packageInfo){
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
      fs.writeFile('/tmp/import-files.json',manifest)
      try{
        const selection=command('library','fileManifest','')
        await writeModel(root,files,selection.files)
        command('library','validateFiles',root)
        folder=selection.folder
      }finally{fs.unlink('/tmp/import-files.json')}
    }
    fs.mkdir('/models/'+id)
    // Keep launcher metadata separate from the imported files.
    fs.writeFile('/models/'+id+'/.folder',folder||'')
    inspect(id)
    if(!folder)fs.writeFile('/models/'+id+'/.folder',models.get(id).folder)
    cacheModel(id)
    writing=true
    await sync(root,false)
    await sync('/models',false)
    return {id}
  }catch(error){
    models.delete(id)
    removeIndex(id)
    if(writing)discard(root)
    throw error
  }finally{release(root)}
}

async function writeModel(root,files,entries){
  if(entries.length!==files.length)throw Error('invalid-model')
  for(const [index,[name,size]] of entries.entries()){
    const file=files[index]
    if(file.size!==size)throw Error('invalid-model')
    const path=root+'/'+name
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
  removeIndex(id)
  try{await sync('/models',false)}
  catch(error){
    await sync('/models',true)
    throw error
  }
  models.delete(id)
  discard(path)
}

async function manage(id,action,value){
  if(!models.has(id))throw Error('not-found')
  const path=library(id)
  if(!launcher)return manageMounted(id,action,value)
  mount(path)
  try{
    await sync(path,true)
    const result=await manageMounted(id,action,value)
    if(action==='save'||action==='refresh'){
      cacheModel(id)
      await sync('/models',false)
    }
    return result
  }finally{release(path)}
}
async function manageMounted(id,action,value){
  const path=library(id)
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

function validatedSettings(body){
  if(typeof body!=='string')throw Error('invalid')
  if(new TextEncoder().encode(body).byteLength>lcdMaxBytes)
    throw Object.assign(Error('invalid'),{status:413})
  return command('library','lcdSettings',body)
}

const operations={
  async init(url,settings,id){
    self.importScripts(url)
    core=await self.CasioEmuCoreModule({locateFile:file=>new URL(file,url).href})
    fs=core.FS
    const policy=command('library','lcdPolicy')
    lcdMaxBytes=policy.maxBytes
    let accepted=true
    try{lcd=validatedSettings(settings)}
    catch{lcd=policy.settings;accepted=false}
    launcher=!id
    if(id){
      if(!/^\d+-\d+$/.test(id))throw Error('Invalid model ID')
      mount(library(id))
      await openModel(id)
      setInterval(()=>enqueue(save).catch(console.error),15000)
    }else{
      mount('/models')
      await sync('/models',true)
      await refresh(true)
    }
    return {settings:lcd,rates:policy.rates,accepted}
  },
  startup:()=>command('library','startup',''),
  list:()=>Array.from(models.values(),model=>({...model,state:model.id===active?'running':'off',
    instanceId:model.id===active?active:null,activePresentation:null})),
  panel(id){
    const file=models.get(id).panel
    const path=launcher?cache(id)+'/panel':library(id)+'/'+file
    return new Blob([fs.readFile(path)],{type:(models.get(id).panelSvg ?? /\.svg$/i.test(file))?'image/svg+xml':'image/png'})
  },
  settings(value){
    lcd=validatedSettings(value)
    if(active)core._casioemu_core_set_lcd_ghosting(+lcd.ghosting)
    return lcd
  },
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
