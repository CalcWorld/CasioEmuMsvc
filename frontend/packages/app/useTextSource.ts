import {onBeforeUnmount,ref,shallowRef,watch} from 'vue'
import {nativeBridge,nativeFileRequest} from '../sdk/transport'

const limit=256*1024
type Source={
  name:string
  read:(force:boolean)=>Promise<ArrayBuffer|undefined>
  release?:()=>void
}
type OpenPicker=()=>Promise<FileSystemFileHandle[]>

async function bytes(file:File){
  if(file.size>limit)throw Error('File too large')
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
  const desktop=!!nativeBridge()&&!nativeBridge()?.mobile
  const picker=(window as Window & {showOpenFilePicker?:OpenPicker}).showOpenFilePicker
  const live=desktop || !!picker
  let last:string|undefined
  let retryRead=false

  function detach(){
    source.value?.release?.()
    source.value=undefined
    last=undefined
    retryRead=false
    preview.value=''
    failure.value=''
  }
  async function refresh(force=true){
    const current=source.value
    if(!current||busy.value)return
    busy.value=true
    try{
      const data=await current.read(force||retryRead)
      retryRead=false
      if(!data||current!==source.value)return
      if(data.byteLength>limit)throw Error('File too large')
      const text=new TextDecoder('utf-8',{fatal:true}).decode(data)
      if(!force && text===last){
        preview.value=text
        failure.value=''
        return
      }
      if(!force && failure.value && preview.value===text)return
      preview.value=text
      await load(text)
      if(current===source.value){last=text;failure.value=''}
    }catch{
      if(current===source.value){
        // A replaced or temporarily unreadable file may come back unchanged.
        retryRead=true
        failure.value='Rop.FileFailed'
      }
    }finally{busy.value=false}
  }
  async function choose(file?:File){
    if(busy.value)return
    busy.value=true
    let next:Source|undefined
    try{
      if(desktop){
        const reply=await nativeFileRequest('file-text',{},lifetime.signal)
        if(reply.status===204)return
        if(!reply.ok)throw Error()
        const {name,token}=await reply.json()
        next={name,async read(force){
          const r=await nativeFileRequest('file-read',{token,force},lifetime.signal)
          if(!r.ok)throw Error()
          if(r.status!==204)return r.arrayBuffer()
        },release(){void nativeFileRequest('file-release',{token}).catch(()=>{})}}
      }else if(file){
        next={name:file.name,read:()=>bytes(file)}
      }else if(picker){
        const [handle]=await picker.call(window)
        next={name:handle.name,read:async()=>bytes(await handle.getFile())}
      }else{
        input.value?.click()
        return
      }
    }catch(e){
      if((e as Error).name!=='AbortError')failure.value='Rop.FileFailed'
      return
    }finally{busy.value=false}
    if(lifetime.signal.aborted){next.release?.();return}
    detach()
    source.value=next
    await refresh()
  }
  function selected(event:Event){
    const el=event.target as HTMLInputElement
    const file=el.files?.[0]
    el.value=''
    if(file)void choose(file)
  }
  watch(()=>live && automatic.value && visible() && source.value,(current,_,cleanup)=>{
    if(!current)return
    const timer=window.setInterval(()=>{if(!document.hidden)void refresh(false)},1000)
    cleanup(()=>clearInterval(timer))
  })
  onBeforeUnmount(()=>{lifetime.abort();detach()})
  return {source,input,automatic,busy,failure,preview,live,choose,selected,detach,refresh}
}
