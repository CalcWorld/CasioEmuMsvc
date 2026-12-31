import {ref,type InjectionKey} from 'vue'

// The empty key is the main debugger. Docked panels stay below all windows.
export function createWindowStack(){
  const order=ref<string[]>([''])
  // Focus is a window property, not the active docked tool or z-order.
  // Remember pointer focus across an OS window blur (e.g. a nonfocusable title).
  const owner=ref<string|undefined>('')
  const foreground=ref(true)
  const activate=(tab:string|undefined)=>{owner.value=tab}
  const setForeground=(value:boolean)=>{foreground.value=value}
  const active=(tab='')=>foreground.value&&owner.value===tab
  function raise(tab=''){
    if(order.value.at(-1)===tab)return
    order.value=[...order.value.filter(id=>id!==tab),tab]
  }
  function sync(tabs:string[]){
    const keep=new Set(['',...tabs])
    if(owner.value!==undefined&&!keep.has(owner.value))activate('')
    order.value=order.value.filter(id=>keep.has(id))
    for(const id of tabs)if(!order.value.includes(id))order.value.push(id)
  }
  return {raise,sync,activate,setForeground,active,layer:(tab='')=>5+order.value.indexOf(tab)}
}
export const windowStackKey:InjectionKey<ReturnType<typeof createWindowStack>>=Symbol()
