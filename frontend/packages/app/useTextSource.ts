import {onBeforeUnmount,ref,shallowRef,watch} from 'vue'
import {nativeBridge,nativeFileRequest} from '../sdk/transport'

const limit=256*1024
type Source={
  name:string
  read:(force:boolean)=>Promise<ArrayBuffer|undefined>
  restored?:boolean
  remember?:(enabled:boolean)=>Promise<void>
  release?:()=>void
}
// IndexedDB can structured-clone a real file handle without copying its contents.
function filePreference(operation:'get'|'put'|'delete',handle?:FileSystemFileHandle){
  return new Promise<FileSystemFileHandle|undefined>((resolve,reject)=>{
    const open=indexedDB.open('casioemu-custom-text',1)
    open.onupgradeneeded=()=>open.result.createObjectStore('files')
    open.onerror=()=>reject(open.error)
    open.onblocked=()=>reject(Error('Storage blocked'))
    open.onsuccess=()=>{
      const db=open.result
      try{
        const tx=db.transaction('files',operation==='get'?'readonly':'readwrite')
        const store=tx.objectStore('files')
        const get=operation==='get'?store.get('last'):undefined
        if(operation==='put')store.put(handle,'last')
        if(operation==='delete')store.delete('last')
        tx.oncomplete=()=>resolve(get?.result)
        tx.onabort=()=>reject(tx.error)
      }catch(e){reject(e)}
      finally{db.close()}
    }
  })
}

type ReadHandle=FileSystemFileHandle & {
  requestPermission?:(options:{mode:'read'})=>Promise<PermissionState>
}
type OpenPicker=()=>Promise<FileSystemFileHandle[]>

class TooLarge extends Error {}

async function bytes(file:File){
  if(file.size>limit)throw new TooLarge()
  return file.arrayBuffer()
}

// Keep the read capability local to this debugger. A remote headless server
// receives only text, never the client path or a file handle.
export function useTextSource(visible:()=>boolean,load:(text:string)=>Promise<unknown>){
  const source=shallowRef<Source>()
  const input=ref<HTMLInputElement>()
  const automatic=ref(true)
  const busy=ref(false)
  const failure=ref('')
  const preview=ref('')
  const lifetime=new AbortController()
  const native=nativeBridge()
  const remembered=ref(false)
  const grantFailure=ref(false)
  const picker=(window as Window & {showOpenFilePicker?:OpenPicker}).showOpenFilePicker
  const live=!!native || !!picker
  let last:string|undefined
  let retryRead=false
  let polling:Promise<void>|undefined

  function detach(){
    source.value?.release?.()
    source.value=undefined
    remembered.value=grantFailure.value=false
    last=undefined
    retryRead=false
    preview.value=''
    failure.value=''
  }
  // Serialize reads without toggling the controls for background polls.
  async function refresh(){
    if(!source.value||busy.value)return
    busy.value=true
    try{
      if(polling)await polling
      if(source.value)await read(source.value,true)
    }finally{busy.value=false}
  }
  async function read(current:Source,force:boolean){
    let problem='Rop.FileFailed'
    try{
      const data=await current.read(force||retryRead)
      retryRead=false
      if(!data||current!==source.value)return
      if(data.byteLength>limit)throw new TooLarge()
      problem='Rop.BadEncoding'
      const text=new TextDecoder('utf-8',{fatal:true}).decode(data)
      if(!force && text===last && preview.value===text){
        preview.value=text
        failure.value=''
        return
      }
      if(!force && failure.value==='Rop.BadFormat' && preview.value===text)return
      problem='Rop.BadFormat'
      preview.value=text
      await load(text)
      if(current===source.value){last=text;failure.value=''}
    }catch(e){
      if(current===source.value){
        // A replaced or temporarily unreadable file may come back unchanged.
        retryRead=problem==='Rop.FileFailed'
        failure.value=e instanceof TooLarge?'Rop.TooLarge':
          (e as Error).name==='NotAllowedError'?'Rop.ReadPermission':problem
      }
    }
  }
  async function toggleRemember(){
    const current=source.value
    if(!current?.remember || busy.value)return
    busy.value=true
    grantFailure.value=false
    try{
      if(polling)await polling
      if(current!==source.value)return
      await current.remember(!remembered.value)
      remembered.value=!remembered.value
      // After a cold start there is no temporary picker grant to fall back to.
      if(current.restored&&!remembered.value)detach()
    }catch{grantFailure.value=true}
    finally{busy.value=false}
  }
  async function manual(){
    if(remembered.value)await toggleRemember()
    if(!remembered.value)detach()
  }
  async function choose(file?:File,restore=false){
    if(busy.value)return
    busy.value=true
    let next:Source|undefined
    try{
      if(native){
        if(polling)await polling
        if(lifetime.signal.aborted)return
        const reply=await nativeFileRequest('file-text',{restore},lifetime.signal)
        if(reply.status===204)return
        if(!reply.ok)throw Error()
        const {name,token}=await reply.json()
        next={name,restored:restore && native.mobile,remember:async enabled=>{
          const r=await nativeFileRequest('file-remember',{token,enabled},lifetime.signal)
          if(!r.ok)throw Error()
        },async read(force){
          const r=await nativeFileRequest('file-read',{token,force},lifetime.signal)
          if(r.status===413)throw new TooLarge()
          if(!r.ok)throw Error()
          if(r.status!==204)return r.arrayBuffer()
        },release(){void nativeFileRequest('file-release',{token}).catch(()=>{})}}
      }else if(file){
        next={name:file.name,read:()=>bytes(file)}
      }else if(picker){
        const handle:ReadHandle|undefined=restore?await filePreference('get'):(await picker.call(window))[0]
        if(!handle)return
        next={
          name:handle.name,
          async remember(enabled){await filePreference(enabled?'put':'delete',handle)},
          async read(force){
            // Only a user gesture can renew a browser's read permission.
            if(force && failure.value==='Rop.ReadPermission')await handle.requestPermission?.({mode:'read'})
            return bytes(await handle.getFile())
          }
        }
      }else{
        input.value?.click()
        return
      }
    }catch(e){
      if(!restore && (e as Error).name!=='AbortError')failure.value='Rop.FileFailed'
      return
    }finally{busy.value=false}
    if(lifetime.signal.aborted){next.release?.();return}
    detach()
    source.value=next
    remembered.value=restore
    // Persistence may fail even when the temporary read grant works.
    if(!restore && next.remember)await toggleRemember()
    await refresh()
  }
  function selected(event:Event){
    const el=event.target as HTMLInputElement
    const file=el.files?.[0]
    el.value=''
    if(file)void choose(file)
  }
  if(live){
    let attempted=false
    watch(visible,shown=>{
      if(!shown||attempted)return
      attempted=true
      void choose(undefined,true)
    },{immediate:true})
  }
  watch(()=>live && automatic.value && visible() && source.value,(current,_,cleanup)=>{
    if(!current)return
    const timer=window.setInterval(()=>{
      if(document.hidden||busy.value||polling||source.value!==current||failure.value==='Rop.ReadPermission')return
      polling=read(current,false).finally(()=>{polling=undefined})
    },1000)
    cleanup(()=>clearInterval(timer))
  })
  onBeforeUnmount(()=>{lifetime.abort();detach()})
  return {source,input,automatic,busy,failure,preview,live,choose,selected,manual,refresh,remembered,grantFailure,toggleRemember}
}
