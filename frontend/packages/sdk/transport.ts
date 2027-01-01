import type { Model } from './protocol.ts'
type SharedEvent={additionalData:number,getBuffer():ArrayBuffer}
type Bridge = { mobile?:boolean, shared?:boolean, readPacket?:(id:number)=>Promise<ArrayBuffer|null>, send: (message:string) => void, listen?: (receive:(data:unknown)=>void)=>void }
export function nativeBridge(target?:Window):Bridge|undefined {
  if(!target && typeof window==='undefined')return
  target??=window
  type View = Window & {
    casioAndroid?:{postMessage(message:string):void,onmessage:((e:MessageEvent)=>void)|null}
    chrome?:{webview?:{postMessage(message:string):void,addEventListener(type:'message',receive:(e:{data:unknown})=>void):void,
      addEventListener(type:'sharedbufferreceived',receive:(e:SharedEvent)=>void):void,releaseBuffer?(data:ArrayBuffer):void}}
  }
  const view=target as View
  const url=new URL(target.location.href==='about:blank'?target.document.baseURI:target.location.href)
  // Only these in-process resource origins select the native adapter. The
  // host independently enforces source/frame checks for each invocation.
  if (url.origin==='https://casioemu.invalid' && view.chrome?.webview) {
    const host=view.chrome.webview
    return {send:message=>host.postMessage(message),shared:!!host.releaseBuffer,listen(receive){
      host.addEventListener('message',e=>receive(e.data))
      if(host.releaseBuffer)host.addEventListener('sharedbufferreceived',event=>{
        const data=event.getBuffer()
        const accept=receivers.get(event.additionalData)
        const release=()=>host.releaseBuffer!(data)
        if(accept)accept({type:'mapping',id:event.additionalData,data,release})
        else release()
      })
    }}
  }
  if(url.origin==='https://appassets.androidplatform.net' && view.casioAndroid) {
    const host=view.casioAndroid
    return {mobile:true,send:message=>host.postMessage(message),readPacket:id=>readAndroidPacket(host,id),listen(receive){
      host.onmessage=event=>{
        if(event.data instanceof ArrayBuffer) {
          // A small Android-only envelope identifies the packet, so a delayed
          // reply cannot satisfy the next channel after reconnection.
          const data=event.data
          if(data.byteLength>=8) {
            const envelope=new DataView(data)
            finishAndroidPacket(envelope.getUint32(0,true),envelope.getUint32(4,true),data.slice(8))
          }
          return
        }
        try {
          const value=typeof event.data==='string'?JSON.parse(event.data):event.data
          if(value?.type==='android-packet-unavailable')finishAndroidPacket(value.id,value.nonce,null)
          else receive(value)
        } catch { /* Ignore malformed transport notifications. */ }
      }
    }}
  }
  if (url.protocol==='casioemu:' && url.hostname==='app')
    return {
      send:message=>target.document.dispatchEvent(new CustomEvent('casio-native-request',{detail:message})),
      readPacket:id=>readWebKitPacket(target,id)
    }
}

let packetNonce=0
let androidPacket:{id:number,nonce:number,finish:(data:ArrayBuffer|null)=>void}|undefined
function finishAndroidPacket(id:number,nonce:number,data:ArrayBuffer|null) {
  if(androidPacket?.id===id&&androidPacket.nonce===nonce)androidPacket.finish(data)
}
function readAndroidPacket(host:{postMessage(message:string):void},id:number):Promise<ArrayBuffer|null> {
  androidPacket?.finish(null)
  const nonce=packetNonce=(packetNonce+1)>>>0
  return new Promise(resolve=>{
    const finish=(data:ArrayBuffer|null)=>{
      clearTimeout(timer)
      if(androidPacket?.id===id&&androidPacket.nonce===nonce)androidPacket=undefined
      resolve(data)
    }
    const timer=setTimeout(()=>finish(null),2000)
    androidPacket={id,nonce,finish}
    try {host.postMessage('android-packet:'+id+':'+nonce)}catch{finish(null)}
  })
}
export type DisplayLayout=Pick<Model,'pixel'|'icons'|'ink'>
export interface LocalBackend {
  display?():DisplayLayout
  request(path:string, options?:RequestInit):Promise<Response>
  connect(id:string):BinaryConnection
  panel(id:string):string
  modelWindow?:(id:string)=>Window|undefined
  importModel?(files:File[],manifest:string):Promise<void>
  save?():Promise<void>
}
export let localBackend:LocalBackend|undefined
export function useLocalBackend(backend:LocalBackend){localBackend=backend}
export function singleWindowHost(){return Boolean(nativeBridge()?.mobile)}

// WebKit's isolated world relays a transferable buffer back to this document.
// A missing or incompatible relay must not stall the channel.
function readWebKitPacket(view:Window,id:number):Promise<ArrayBuffer|null> {
  return new Promise(resolve=>{
    const timer=view.setTimeout(()=>finish(null),2000)
    function finish(data:ArrayBuffer|null){
      view.clearTimeout(timer)
      view.removeEventListener('message',receive)
      resolve(data)
    }
    function receive(event:MessageEvent){
      const msg=event.data
      if(event.source===view && msg?.type==='casio-native-packet' && msg.id===id)
        finish(msg.data instanceof ArrayBuffer ? msg.data : null)
    }
    view.addEventListener('message',receive)
    view.document.dispatchEvent(new CustomEvent('casio-native-read',{detail:String(id)}))
  })
}

type Message = {type:string,id:number,status:number,length:number,binary?:boolean,chunkSize?:number,payload:string,headers?:HeadersInit}
const block = 48*1024
const mobileUploadBlock = 192*1024
const headers = ['content-type','x-casioemu-package-name','x-casioemu-package-password']
let token=0
const nextId=()=>token=(token+1)>>>0
type Mapping={type:'mapping',id:number,data:ArrayBuffer,release:()=>void}
const receivers=new Map<number,(msg:Message|Mapping)=>void>()
let listening=false

function attach() {
  if(listening)return
  listening=true
  const receive=(data:unknown)=>{
    const msg=data as Message
    if(msg && Number.isSafeInteger(msg.id)) receivers.get(msg.id)?.(msg)
  }
  const bridge=nativeBridge()
  if(bridge?.listen)bridge.listen(receive)
  else window.addEventListener('casio-native',event=>receive((event as CustomEvent<Message>).detail))
}

function encoded(data:Uint8Array) {
  let text=''
  for(let i=0;i<data.length;i+=0x4000)text+=String.fromCharCode(...data.subarray(i,i+0x4000))
  return btoa(text)
}
function decoded(text:string) {
  const bytes=atob(text)
  const result=new Uint8Array(bytes.length)
  for(let i=0;i<bytes.length;i++)result[i]=bytes.charCodeAt(i)
  return result
}
const send=(msg:object)=>nativeBridge()!.send(JSON.stringify(msg))

// WebView2 handles the permission for this gesture. WebKit and Android
// expose plain text through their document-scoped host instead.
export async function pasteText(event:MouseEvent):Promise<string>{
  if(!event.isTrusted || navigator.userActivation?.isActive===false)throw new Error('User action required')
  const host=nativeBridge()
  if(!host || (!host.mobile && location.protocol!=='casioemu:'))return navigator.clipboard.readText()
  attach()
  const id=nextId()
  return new Promise<string>((resolve,reject)=>{
    const timer=setTimeout(()=>finish(),5000)
    function finish(text?:string){
      clearTimeout(timer)
      receivers.delete(id)
      if(typeof text==='string')resolve(text)
      else reject(new Error('Clipboard text unavailable'))
    }
    receivers.set(id,msg=>{if(msg.type==='paste-text' && 'payload' in msg)finish(msg.payload)})
    try{host.send('paste-text:'+id)}catch{finish()}
  })
}

async function nativeRequest(create:(id:number,length:number)=>object,body?:BodyInit|null,signal?:AbortSignal|null) {
  attach()
  // A chosen File is already a Blob. Keep it intact and read only the
  // next acknowledged chunk; do not materialize a duplicate whole upload.
  const input=body==null?new Blob():body instanceof Blob?body:await new Response(body).blob()
  const mobile=!!nativeBridge()?.mobile
  signal?.throwIfAborted()
  const id=nextId()
  return new Promise<Response>((resolve,reject)=>{
    let offset=0,downloaded=0,status=200,responseHeaders:HeadersInit|undefined, output=new Uint8Array()
    let uploadBlock=block,uploading=false
    const finish=()=>{
      clearTimeout(timer)
      signal?.removeEventListener('abort',abort)
      receivers.delete(id)
    }
    const abort=()=>{
      finish()
      try{send({type:'cancel',id})}catch{}
      reject(signal?.reason??Error('Native request interrupted'))
    }
    let timer=setTimeout(abort,120000)
    const arm=()=>{clearTimeout(timer);timer=setTimeout(abort,120000)}
    signal?.addEventListener('abort',abort,{once:true})
    receivers.set(id,async msg=>{
      if('release' in msg)return msg.release()
      try {
        // An OS picker can legitimately remain open indefinitely. The
        // bounded operation timeout resumes once actual file work begins.
        if(msg.type==='picking'){clearTimeout(timer);return}
        if(msg.type==='processing'){arm();return}
        if(msg.type==='ack' && offset<input.size){
          if(uploading)return
          if(!offset && mobile && msg.chunkSize===mobileUploadBlock)uploadBlock=mobileUploadBlock
          uploading=true
          const end=Math.min(offset+uploadBlock,input.size)
          const bytes=new Uint8Array(await input.slice(offset,end).arrayBuffer())
          if(!receivers.has(id))return // canceled while the provider was reading
          if(bytes.length!==end-offset)throw Error('Incomplete native upload')
          const payload=encoded(bytes)
          offset=end
          uploading=false
          send({type:'upload',id,payload})
        } else if(msg.type==='reply'){
          status=msg.status
          responseHeaders=msg.headers
          if(!msg.length){
            const res=new Response(null,{status,headers:responseHeaders})
            finish()
            resolve(res)
          }else{
            output=new Uint8Array(msg.length)
            send({type:'pull',id})
          }
        } else if(msg.type==='chunk'){
          const part=decoded(msg.payload)
          if(!part.length || part.length!==Math.min(block,output.length-downloaded))throw Error('Invalid native chunk')
          output.set(part,downloaded)
          downloaded+=part.length
          if(downloaded===output.length){
            const res=new Response(output.buffer,{status,headers:responseHeaders})
            finish()
            resolve(res)
          }else send({type:'pull',id})
        }
      } catch(error) {
        if(!receivers.has(id))return // abort already completed this asynchronous request
        finish()
        send({type:'cancel',id})
        reject(error)
      }
    })
    try {send(create(id,input.size))}
    catch(error) {finish();reject(error)}
  })
}

// Native file dialogs keep the selected file in the host. Only small
// metadata/opaque tokens travel through the ordinary JSON management bridge.
export function nativeFileRequest(type:'file-folder'|'file-text'|'file-remember'|'file-read'|'file-pick'|'file-import'|'file-release'|'file-export',fields:object={},signal?:AbortSignal):Promise<Response>{
  if(!nativeBridge())return Promise.reject(Error('Native file picker unavailable'))
  return nativeRequest(id=>({...fields,type,id}),undefined,signal)
}

// Android SAF exports use the same bounded IPC chunk size as management
// transfers, but stream directly to the chosen document instead of a blob URL.
export function saveAndroidFile(blob:Blob,name:string):Promise<boolean> {
  attach()
  const host=nativeBridge()
  if(!host?.mobile)return Promise.reject(Error('Native file saver unavailable'))
  const id=nextId()
  return new Promise((resolve,reject)=>{
    let offset=0,finished=false
    const send=(msg:object)=>host.send('android-save:'+JSON.stringify({id,...msg}))
    let timer:ReturnType<typeof setTimeout>
    const finish=(saved:boolean,error?:unknown)=>{
      if(finished)return
      finished=true;clearTimeout(timer);receivers.delete(id)
      if(error) {try{send({type:'cancel'})}catch{};reject(error)}
      else resolve(saved)
    }
    const arm=()=>{clearTimeout(timer);timer=setTimeout(()=>finish(false,Error('Native save timed out')),120000)}
    receivers.set(id,async msg=>{
      if('release' in msg)return msg.release()
      try {
        if(msg.type==='android-save-picking'){clearTimeout(timer);return}
        arm()
        if(msg.type==='android-save-done')finish(true)
        else if(msg.type==='android-save-cancel')finish(false)
        else if(msg.type==='android-save-failed')finish(false,Error('Native save failed'))
        else if(msg.type==='android-save-ack'&&offset<blob.size){
          const end=Math.min(offset+block,blob.size)
          const payload=encoded(new Uint8Array(await blob.slice(offset,end).arrayBuffer()))
          if(finished)return
          send({type:'chunk',offset,payload});offset=end
        }
      }catch(error){finish(false,error)}
    })
    arm()
    try{send({type:'open',length:blob.size,name,mime:blob.type||'application/octet-stream'})}
    catch(error){finish(false,error)}
  })
}

export async function request(path:string,options?:RequestInit) {
  if(localBackend)return localBackend.request(path,options)
  const present=new Headers(options?.headers)
  if(!nativeBridge()){
    // HTTP field parsers can trim non-ASCII bytes at either edge of a password.
    const key='X-CasioEmu-Package-Password'
    const password=present.get(key)
    if(!password)return fetch(path,options)
    present.delete(key)
    present.set(key+'-Base64',btoa(password))
    return fetch(path,{...options,headers:present})
  }
  const forwarded=Object.fromEntries(headers.flatMap(name=>{
    const value=present.get(name)
    return value===null?[]:[[name,btoa(value)]]
  }))
  return nativeRequest((id,length)=>({type:'request',id,path,length,method:options?.method?.toUpperCase()??'GET',headers:forwarded,largeUpload:nativeBridge()?.mobile||undefined}),
    options?.body,options?.signal)
}

export async function openNativeAuthorization(url:string) {
  return (await nativeRequest(id=>({type:'authorize',id,url}))).ok
}

export interface BinaryConnection {
  onmessage: ((event:{data:ArrayBuffer|unknown[]})=>void)|null
  onclose: (()=>void)|null
  readonly readyState:number
  send(data:Uint8Array):void
  close():void
}

export function openConnection(instance:string):BinaryConnection {
  if(localBackend)return localBackend.connect(instance)
  const bridge=nativeBridge()
  if(!bridge){
    const ws=new WebSocket(/^wss?:\/\//.test(instance)?instance:location.origin.replace(/^http/,'ws')+'/ws?id='+encodeURIComponent(instance))
    ws.binaryType='arraybuffer'
    return ws as unknown as BinaryConnection
  }
  attach()
  const id=nextId()
  let ready=0
  let mapping:Mapping|undefined
  function dispose(){
    ready=3
    receivers.delete(id)
    mapping?.release()
    mapping=undefined
  }
  const connection:BinaryConnection={
    onmessage:null,onclose:null,
    get readyState(){return ready},
    send(data){if(ready===1)send({type:'send',id,payload:encoded(data)})},
    close(){
      dispose()
      send({type:'close',id})
    }
  }
  receivers.set(id,async msg=>{
    if('release' in msg){
      mapping?.release()
      mapping=msg
      send({type:'mapped',id})
    } else if(msg.type==='opened')ready=1
    else if(msg.type==='packet' && ready===1){
      let packet:ArrayBuffer|null|undefined
      if(msg.binary){
        packet=await bridge.readPacket?.(id).catch(()=>null)
        if(ready!==1)return
        if(!packet || packet.byteLength!==msg.length){
          send({type:'fallback',id})
          return
        }
      }
      try {
        // MessagePack binary fields may outlive this callback. Copy before
        // returning the credit that lets the host overwrite the shared slot.
        const data=packet ?? (msg.length && mapping ? mapping.data.slice(0,msg.length) : decoded(msg.payload).buffer)
        connection.onmessage?.({data})
      }
      finally {if(ready===1)send({type:'credit',id})}
    } else if(msg.type==='closed'){
      dispose()
      connection.onclose?.()
    }
  })
  send({type:'open',id,instance,shared:bridge.shared,binary:!!bridge.readPacket})
  return connection
}

export function transportReachable(){return !!localBackend || !!nativeBridge() || navigator.onLine}
export function watchConnectivity(on:()=>void,off:()=>void) {
  if(nativeBridge())return ()=>{}
  window.addEventListener('offline',off)
  window.addEventListener('online',on)
  return ()=>{
    window.removeEventListener('offline',off)
    window.removeEventListener('online',on)
  }
}

// WebKit custom-scheme subresources may be treated as opaque for canvas.
// Decode panel bytes into a Blob owned by the app document when needed.
export function panelBlobNeeded(){
  return typeof location!=='undefined' && location.protocol==='casioemu:' && !!nativeBridge()
}
