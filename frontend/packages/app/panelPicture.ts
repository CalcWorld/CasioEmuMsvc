import { ref, watch, type Ref } from 'vue'
import { apiFetch } from '../sdk'
import { panelBlobNeeded } from '../sdk/transport'

export function panelPicture(path:Readonly<Ref<string>>) {
  const failed=ref(false)
  if(!panelBlobNeeded())return {url:path,failed}
  const url=ref('')
  watch(path,(src,_,cleanup)=>{
    const cancel=new AbortController()
    let created:string|undefined
    cleanup(()=>{
      cancel.abort()
      if(created)URL.revokeObjectURL(created)
    })
    failed.value=false
    url.value=''
    void (async()=>{
      try {
        const blob=await (await apiFetch(src,{signal:cancel.signal})).blob()
        if(!cancel.signal.aborted)url.value=created=URL.createObjectURL(blob)
      }catch{if(!cancel.signal.aborted)failed.value=true}
    })()
  },{immediate:true})
  return {url,failed}
}
