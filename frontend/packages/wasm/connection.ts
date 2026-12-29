import { encode, decode } from '@msgpack/msgpack'
import { hostLocale } from '../app/i18n'
import { useLocalBackend, type BinaryConnection, type DisplayLayout } from '../sdk/transport'

export type Host={
  manage?(action:string,value:string):Promise<any>
  panel?(id:string):string
  save?():Promise<void>
  info?():{language?:string}
  display?():DisplayLayout
  exchange(channel:number,packet:Uint8Array):Promise<Uint8Array>
}
export type Peer=Window & {casioEmuCoreTools?:Host}

export function connect(host:Host,fps:()=>number):BinaryConnection {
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
    if(open)timer=window.setTimeout(poll,1000/fps()-(performance.now()-start))
  }
  void poll(true)
  return socket
}

export function attachDebugger(){
  const peer:Peer|null=window.parent===window?window.opener:window.parent
  const host=peer?.casioEmuCoreTools
  if(!peer || !host)return false
  if(host.info){
    const sync=()=>{hostLocale.value=host.info?.().language || 'en'}
    sync()
    peer.addEventListener('emu-language-change',sync)
    window.addEventListener('pagehide',event=>{
      if(!event.persisted)peer.removeEventListener('emu-language-change',sync)
    })
  }
  useLocalBackend({
    display:host.display?.bind(host),
    connect:()=>connect(host,()=>document.hidden?5:60),
    panel:id=>host.panel?.(id)??'',
    async request(){return Response.json({instances:[]})},
  })
  return true
}
