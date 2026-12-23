import { watch } from 'vue'
import templates from '../sdk/divkit.json'
import { darkMode } from './preferences'
import { render, createGlobalVariablesController, createVariable, type DivJson, type Variable } from '@divkitframework/divkit/client'
import '@divkitframework/divkit/dist/client.css'
import { customComponents } from './pluginComponents'

type Values=Record<string,unknown>

// Read the same theme tokens as the launcher and debugger. Keep the DivKit
// templates independent of Vue and CSS so native hosts can supply their palette.
const colors=['text','muted','secondary','surface','control','outline','primary','on-primary','danger','danger-fill','accent','line']
function palette(){
  const style=getComputedStyle(document.documentElement)
  return colors.map(token=>{
    const name=token==='line'?'border':token.replaceAll('-','_')
    return ['emu_color_'+name,style.getPropertyValue('--'+token).trim()] as const
  })
}
const hostVariable=(name:string)=>name==='emu_dark'||name.startsWith('emu_color_')

export function mountCard(target:HTMLElement,id:string,document:unknown,initial:Values,
  dispatch:(action:string,values:Values)=>void){
  const json=document as DivJson
  if(!json?.card?.states?.length)throw Error('Missing DivKit card')
  // Keep one controller per card. Write data directly so code and output
  // containing DivKit expression syntax stay literal.
  const controller=createGlobalVariablesController()
  const declarations=(json.card.variables??[]).filter(v=>!hostVariable(v.name))
  controller.setVariable(createVariable('emu_dark','boolean',darkMode.value))
  for(const [name,value] of palette())controller.setVariable(createVariable(name,'color',value))
  for(const v of declarations){
    if(v.type==='property')continue
    const value=Object.hasOwn(initial,v.name)?initial[v.name]:v.value
    controller.setVariable(createVariable(v.name,v.type,value))
  }
  const card={...json.card,variables:declarations.filter(v=>v.type==='property')}
  const instance=render({
    id,target,json:{...json,templates:{...json.templates,...templates},card},customComponents,globalVariablesController:controller,builtinProtocols:[],
    onCustomAction({url,payload}){
      const match=/^emu:\/\/action\/([a-zA-Z0-9_.-]+)$/.exec(url)
      if(match)dispatch(match[1],payload??{})
    },
    onError({error}){console.warn('DivKit '+id,error.message,error.additional)}
  })
  const unwatch=watch(darkMode,value=>{
    const theme:Variable|undefined=controller.getVariable('emu_dark')
    theme?.setValue(value)
    for(const [name,color] of palette()){
      const variable:Variable|undefined=controller.getVariable(name)
      variable?.setValue(color)
    }
  },{flush:'post'})
  return {
    update(values:Values){
      for(const [name,value] of Object.entries(values)){
        if(hostVariable(name))continue
        const variable:Variable|undefined=controller.getVariable(name)
        if(!variable)throw Error('Unknown variable: '+name)
        variable.setValue(value)
      }
    },
    visibility(visible:boolean){
      if(controller.getVariable('emu_visible'))this.update({emu_visible:visible})
    },
    destroy(){unwatch();instance.$destroy()}
  }
}
