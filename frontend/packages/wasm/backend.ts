import { connect, attachDebugger, type Host, type Peer } from './connection'
import { shallowReactive } from 'vue'
import { maxModelBytes } from '../sdk/packageHeader'
import { routes, type Entry, type LcdSettings } from '../sdk/protocol'
import { localBackend, useLocalBackend } from '../sdk/transport'

const params=new URLSearchParams(location.hash.slice(2))
const embedded=params.has('debugger')
const modelId=params.get('id')
const panels=shallowReactive(new Map<string,string>())
let lcd:LcdSettings
let lcdRates:number[]

function startWorker(){
  const worker=new Worker(new URL('./worker.js',import.meta.url))
  let id=0
  const pending=new Map<number,{resolve:(data:any)=>void,reject:(reason:unknown)=>void}>()
  worker.onmessage=({data:{id,result,error,status,field,detail}})=>{
    const call=pending.get(id)
    pending.delete(id)
    if(error)call?.reject(Object.assign(Error(error),{status,field,detail}))
    else call?.resolve(result)
  }
  let failed:Error|undefined
  worker.onerror=e=>{
    failed=Error(e.message)
    for(const call of pending.values())call.reject(failed)
    pending.clear()
  }
  function call(op:string,...args:unknown[]){
    return new Promise<any>((resolve,reject)=>{
      if(failed)return reject(failed)
      worker.postMessage({id:++id,op,args})
      pending.set(id,{resolve,reject})
    })
  }
  const raw=localStorage.getItem('wasm.lcd')
  const ready=call('init',new URL('./CasioEmuCore.js',location.href).href,raw,modelId).then(result=>{
    lcd=result.settings
    lcdRates=result.rates
    if(raw!==null&&!result.accepted&&localStorage.getItem('wasm.lcd')===raw)localStorage.removeItem('wasm.lcd')
  })
  const request=(op:string,...args:unknown[])=>ready.then(()=>call(op,...args))
  const save=()=>void request('save').catch(console.error)
  if(!modelId)return {request,ready}
  window.addEventListener('storage',event=>{
    if(event.key!=='wasm.lcd'||!event.newValue)return
    void request('settings',event.newValue).then(value=>{lcd=value}).catch(console.warn)
  })
  window.addEventListener('pagehide',save)
  document.addEventListener('visibilitychange',()=>{if(document.hidden)save()})
  return {request,ready}
}

export function install(){
  if(embedded)return attachDebugger()
  // Start decoding the launcher's Blob URL before the new worker is ready.
  if(modelId && window.opener){
    try{
      const preview=(window.opener as Peer).casioEmuCoreTools?.panel?.(modelId)
      if(preview)panels.set(modelId,preview)
    }catch{ /* A cross-origin opener cannot supply a preview. */ }
  }
  const {request:call,ready}=startWorker()
  const host:Host={exchange:(channel,packet)=>call('exchange',channel,packet)}
  host.panel=id=>panels.get(id)??''
  ;(window as Peer).casioEmuCoreTools=host
  if(modelId){
    // The debugger attaches to this window's worker, including its panel URL.
    host.save=()=>call('save')
    host.manage=(action,value)=>call('manage',modelId,action,value)
  }
  async function catalog(){
    const models:Entry[]=await call('list')
    for(const m of models){
      if(!panels.has(m.id))panels.set(m.id,URL.createObjectURL(await call('panel',m.id)))
    }
    return models
  }
  function dropPanel(id:string){
    const url=panels.get(id)
    if(url)URL.revokeObjectURL(url)
    panels.delete(id)
  }
  async function libraryRequest(path:string,options?:RequestInit){
    const headers=new Headers(options?.headers)
    const password=new TextDecoder().decode(Uint8Array.from(headers.get('X-CasioEmu-Package-Password')??'',c=>c.charCodeAt(0)))
    if(path===routes.importPackage){
      const file=options?.body
      if(!(file instanceof Blob) || !file.size || file.size>maxModelBytes)return new Response(null,{status:413})
      const bytes=new Uint8Array(await file.arrayBuffer())
      await call('import',null,{bytes,password,name:headers.get('X-CasioEmu-Package-Name')??'model'})
      return new Response(null,{status:201})
    }
    const id=path.match(/\/(\d+-\d+)$/)?.[1]
    if(!id)return new Response(null,{status:404})
    const owner=localBackend?.modelWindow?.(id) as Peer|undefined
    if(path===routes.cloneModel(id) && options?.method==='POST'){
      const optionsBody=JSON.parse(String(options.body))
      if(owner && optionsBody.saves)await owner.casioEmuCoreTools!.save!()
      return Response.json(await call('import',null,null,null,{id,options:optionsBody}))
    }
    if(path===routes.deleteModel(id) && options?.method==='DELETE'){
      if(owner)return Response.json({error:'running'},{status:409})
      await call('remove',id)
      dropPanel(id)
      return done()
    }
    if(path!==routes.editor(id) && path!==routes.exportPackage(id))return new Response(null,{status:404})
    const action=path===routes.exportPackage(id)?'export':options?.method==='PUT'?'save':'editor'
    const value=action==='save'?String(options?.body):password
    // A running worker owns the latest filesystem. Saving a stale launcher
    // mount would roll back any RAM and snapshots created since startup.
    const result=owner?await owner.casioEmuCoreTools!.manage!(action,value):await call('manage',id,action,value)
    if(action==='export')return new Response(result,{headers:{'Content-Type':'application/octet-stream'}})
    if(action==='save'){
      if(owner)await call('manage',id,'refresh','')
      dropPanel(id)
      await catalog()
    }
    return Response.json(result)
  }
  const done=()=>new Response(null,{status:204})
  useLocalBackend({
    connect:()=>connect(host,()=>lcd.fps),
    panel:id=>panels.get(id)??'',
    async save(){await call('save')},
    async importModel(files,manifest){await call('import',files,null,manifest)},
    async request(path,options){
      if(path===routes.startup)return Response.json(await call('startup'))
      if(path===routes.update)return done()
      if(path===routes.catalog)return Response.json({models:await catalog(),selected:'',onlineModels:false,modelTransfer:true})
      if(path===routes.refresh){await call('refresh');return done()}
      if(path===routes.instances)return Response.json({instances:(await catalog()).filter(m=>m.state==='running').map(m=>({...m,modelId:m.id,online:false}))})
      if(path===routes.launch){
        try{
          await Promise.all([catalog(),call('launch',options?.body)])
          return done()
        }
        catch(error){
          if(error instanceof Error && error.message==='instance-limit')
            return Response.json({error:error.message},{status:409})
          throw error
        }
      }
      if(path.startsWith(routes.instances+'/') && options?.method==='DELETE'){
        await call('stop',decodeURIComponent(path.slice(routes.instances.length+1)))
        return done()
      }
      if(path===routes.lcdRates){
        await ready
        return Response.json(lcdRates)
      }
      if(path===routes.lcd){
        await ready
        if(options?.method==='PUT'){
          try{
            lcd=await call('settings',String(options.body))
          }catch(error){
            return new Response(null,{status:(error as {status?:number}).status||400})
          }
          try{localStorage.setItem('wasm.lcd',JSON.stringify(lcd))}
          catch(error){console.warn('LCD settings',error)}
          return done()
        }
        return Response.json(lcd)
      }
      try{return await libraryRequest(path,options)}
      catch(err){
        const e=err as Error & {status?:number,field?:string,detail?:string}
        return Response.json({error:e.message,field:e.field,detail:e.detail},{status:e.status||400})
      }
    }
  })
  return true
}
