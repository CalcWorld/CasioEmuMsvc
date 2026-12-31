import {ref,type InjectionKey} from 'vue'

// The empty key is the main debugger. Docked panels stay below all windows.
export function createWindowStack(){
  const order=ref<string[]>([''])
  function raise(tab=''){
    if(order.value.at(-1)===tab)return
    order.value=[...order.value.filter(id=>id!==tab),tab]
  }
  function sync(tabs:string[]){
    const keep=new Set(['',...tabs])
    order.value=order.value.filter(id=>keep.has(id))
    for(const id of tabs)if(!order.value.includes(id))order.value.push(id)
  }
  return {raise,sync,layer:(tab='')=>5+order.value.indexOf(tab)}
}
export const windowStackKey:InjectionKey<ReturnType<typeof createWindowStack>>=Symbol()
