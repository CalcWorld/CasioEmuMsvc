import { watch } from 'vue'
import { darkMode } from './preferences'
import { render, createGlobalVariablesController, createVariable, type DivJson, type Variable } from '@divkitframework/divkit/client'
import '@divkitframework/divkit/dist/client.css'
import { customComponents } from './pluginComponents'

type Values=Record<string,unknown>

export function mountCard(target:HTMLElement,id:string,document:unknown,initial:Values,
  dispatch:(action:string,values:Values)=>void){
  const json=document as DivJson
  if(!json?.card?.states?.length)throw Error('Missing DivKit card')
  // Keep one controller per card. Write data directly so code and output
  // containing DivKit expression syntax stay literal.
  const controller=createGlobalVariablesController()
  const declarations=json.card.variables??[]
  for(const v of declarations){
    if(v.type==='property')continue
    const value=Object.hasOwn(initial,v.name)?initial[v.name]:v.value
    controller.setVariable(createVariable(v.name,v.type,value))
  }
  const card={...json.card,variables:declarations.filter(v=>v.type==='property')}
  const instance=render({
    id,target,json:{...json,card},customComponents,globalVariablesController:controller,builtinProtocols:[],
    onCustomAction({url,payload}){
      const match=/^emu:\/\/action\/([a-zA-Z0-9_.-]+)$/.exec(url)
      if(match)dispatch(match[1],payload??{})
    },
    onError({error}){console.warn('DivKit '+id,error.message,error.additional)}
  })
  const theme:Variable|undefined=controller.getVariable('emu_dark')
  const unwatch=theme?.getType()==='boolean' ? watch(darkMode,value=>theme.setValue(value),{immediate:true}) : undefined
  return {
    update(values:Values){
      for(const [name,value] of Object.entries(values)){
        const variable:Variable|undefined=controller.getVariable(name)
        if(!variable)throw Error('Unknown variable: '+name)
        variable.setValue(value)
      }
    },
    visibility(visible:boolean){
      if(controller.getVariable('emu_visible'))this.update({emu_visible:visible})
    },
    destroy(){unwatch?.();instance.$destroy()}
  }
}
