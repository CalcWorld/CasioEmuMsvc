import { encode, decode } from '@msgpack/msgpack'
import { hostLocale } from '../app/i18n'
import { routes, type Entry, type LcdSettings } from '../sdk/protocol'
import { useLocalBackend, type BinaryConnection, type DisplayLayout } from '../sdk/transport'

type Host={
  info?():{language?:string}
  display?():DisplayLayout
  exchange(channel:number,packet:Uint8Array):Promise<Uint8Array>
}
type Peer=Window & {casioEmuCoreTools?:Host}
const params=new URLSearchParams(location.hash.slice(2))
const embedded=params.has('debugger')
const panels=new Map<string,string>()
let lcd:LcdSettings=JSON.parse(localStorage.getItem('wasm.lcd')||'null')??{ghosting:false,fps:60}

function startWorker(){
  const worker=new Worker(new URL('./worker.js',import.meta.url))
  let id=0
  const pending=new Map<number,{resolve:(data:any)=>void,reject:(reason:unknown)=>void}>()
  worker.onmessage=({data:{id,result,error}})=>{
    const call=pending.get(id)
    pending.delete(id)
    if(error)call?.reject(Error(error))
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
  const ready=call('init',new URL('./CasioEmuCore.js',location.href).href,lcd)
  const request=(op:string,...args:unknown[])=>ready.then(()=>call(op,...args))
  const save=()=>void request('save').catch(console.error)
  window.addEventListener('pagehide',save)
  document.addEventListener('visibilitychange',()=>{if(document.hidden)save()})
  return request
}

function connect(host:Host):BinaryConnection {
  const channel=crypto.getRandomValues(new Uint32Array(1))[0] || 1
  let open=true, timer=0
  async function send(packet:Uint8Array){
    try {
      const batch=decode(await host.exchange(channel,packet)) as unknown[][]|{error:string}
      if(!Array.isArray(batch))throw Error(batch.error)
      for(const message of batch)if(open)socket.onmessage?.({data:message})
    }catch(error){
      if(!open)return
      console.error(error)
      socket.close()
      socket.onclose?.()
    }
  }
  const socket:BinaryConnection={
    onmessage:null,onclose:null,get readyState(){return open?1:3},send,
    close(){
      if(!open)return
      open=false
      clearTimeout(timer)
      window.removeEventListener('pagehide',hide)
      void send(encode(['detach']))
    }
  }
  function hide(event:PageTransitionEvent){if(!event.persisted)socket.close()}
  window.addEventListener('pagehide',hide)
  async function poll(first=false){
    const start=performance.now()
    await send(encode([first?'attach':'poll']))
    if(open)timer=window.setTimeout(poll,1000/(embedded?30:lcd.fps)-(performance.now()-start))
  }
  void poll(true)
  return socket
}

export function install(){
  const call=embedded?null:startWorker()
  const peer:Peer|null=embedded?(window.parent===window?window.opener:window.parent):null
  if(peer?.casioEmuCoreTools?.info){
    const sync=()=>{hostLocale.value=peer.casioEmuCoreTools?.info?.().language || 'en'}
    sync()
    peer.addEventListener('emu-language-change',sync)
    window.addEventListener('pagehide',event=>{
      if(!event.persisted)peer.removeEventListener('emu-language-change',sync)
    })
  }
  const host:Host=call?{exchange:(channel,packet)=>call('exchange',channel,packet)}
    :peer?.casioEmuCoreTools!
  async function catalog(){
    const models:Entry[]=await call!('list')
    for(const m of models){
      if(!panels.has(m.id))panels.set(m.id,URL.createObjectURL(await call!('panel',m.id)))
    }
    return models
  }
  const done=()=>new Response(null,{status:204})
  useLocalBackend({
    display:host?.display?.bind(host),
    connect:()=>connect(host),
    panel:id=>panels.get(id)??'',
    async save(){await call!('save')},
    async importModel(files){await call!('import',files)},
    async request(path,options){
      if(!call)return Response.json({instances:[]})
      if(path===routes.catalog)return Response.json({models:await catalog(),selected:'',onlineModels:false,modelTransfer:false})
      if(path===routes.refresh){await call('refresh');return done()}
      if(path===routes.instances)return Response.json({instances:(await catalog()).filter(m=>m.state==='running').map(m=>({...m,modelId:m.id,online:false}))})
      if(path===routes.launch){
        try{await call('launch',options?.body);return done()}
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
      if(path===routes.lcd){
        if(options?.method==='PUT'){
          lcd=JSON.parse(String(options.body))
          localStorage.setItem('wasm.lcd',JSON.stringify(lcd))
          await call('settings',lcd)
        }
        return Response.json(lcd)
      }
      return new Response(null,{status:404})
    }
  })
}
