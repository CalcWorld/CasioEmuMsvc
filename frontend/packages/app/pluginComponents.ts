import type { DivExtensionContext, CustomComponentDescription } from '@divkitframework/divkit/client'

// DivKit supplies a context scoped to this card, including its local variables.
abstract class PluginElement extends HTMLElement {
  private cleanup:(()=>void)[]=[]
  protected root=this.attachShadow({mode:'open'})
  protected abstract mount(context:DivExtensionContext):()=>void
  divKitApiCallback(context:DivExtensionContext){
    this.style.cssText='display:block;width:100%;height:100%;min-width:0;pointer-events:auto'
    const variable=context.variables.get(this.dataset.variable??'')
    if(variable?.getType()!=='string')throw Error('Missing string binding: '+this.dataset.variable)
    this.cleanup.push(this.mount(context))
  }
  protected label(context:DivExtensionContext,element:HTMLElement){
    const label=context.variables.get(this.dataset.label??'')
    if(label)this.cleanup.push(label.subscribe(text=>element.setAttribute('aria-label',String(text))))
  }
  disconnectedCallback(){
    for(const dispose of this.cleanup.splice(0))dispose()
  }
}

class PluginEditor extends PluginElement {
  protected mount(context:DivExtensionContext){
    let disposed=false
    let destroy:(()=>void)|undefined
    const variable=context.variables.get(this.dataset.variable!)!
    const action=this.dataset.submit
    const submit=action?()=>context.execAction({
      log_id:'submit',url:'emu://action/'+action,payload:{source:'@{'+variable.getName()+'}'}
    }):undefined
    import('./pluginEditor').then(async({createEditor})=>{
      const language=this.dataset.language==='python'?(await import('@codemirror/lang-python')).python():[]
      if(disposed)return
      const editor=createEditor(this.root,variable,language,submit)
      destroy=editor.destroy
      this.label(context,editor.input)
    }).catch(error=>{
      if(!disposed)this.root.textContent=String(error)
    })
    return ()=>{disposed=true;destroy?.()}
  }
}

class PluginCommand extends PluginElement {
  protected mount(context:DivExtensionContext){
    const input=document.createElement('input')
    input.placeholder='>>>'
    input.autocomplete='off'
    input.spellcheck=false
    input.style.cssText='box-sizing:border-box;width:100%;height:100%;border:1px solid var(--outline);border-radius:3px;padding:0 10px;font:14px Consolas,monospace;color:var(--text);background:var(--field)'
    this.root.replaceChildren(input)
    this.label(context,input)
    const variable=context.variables.get(this.dataset.variable!)!
    const busy=context.variables.get(this.dataset.busy??'')
    const unsubscribe=busy?.subscribe(value=>{input.readOnly=!!value})
    const history:string[]=[]
    let index=0,draft=''
    input.onkeydown=event=>{
      if(event.isComposing||input.readOnly)return
      if(event.key==='Enter'&&input.value.trim()){
        variable.setValue(input.value)
        context.execAction({log_id:'command',url:'emu://action/'+this.dataset.submit,
          payload:{source:'@{'+variable.getName()+'}'}})
        if(history.at(-1)!==input.value)history.push(input.value)
        if(history.length>100)history.shift()
        index=history.length
        draft=input.value=''
      }else if(event.key==='ArrowUp'||event.key==='ArrowDown'){
        if(index===history.length)draft=input.value
        index=Math.max(0,Math.min(history.length,index+(event.key==='ArrowUp'?-1:1)))
        input.value=history[index]??draft
      }else return
      event.preventDefault()
    }
    return ()=>unsubscribe?.()
  }
}

class PluginConsole extends PluginElement {
  protected mount(context:DivExtensionContext){
    const log=document.createElement('pre')
    log.tabIndex=0
    log.setAttribute('role','log')
    log.setAttribute('aria-live','off')
    log.style.cssText='box-sizing:border-box;margin:0;height:100%;overflow:auto;white-space:pre-wrap;overflow-wrap:anywhere;user-select:text;cursor:text;padding:10px 12px;border-radius:3px;background:#142e2d;color:#d7f4eb;font:13px/1.55 Consolas,monospace'
    this.root.replaceChildren(log)
    this.label(context,log)
    let length=0
    const unsubscribe=context.variables.get(this.dataset.variable!)!.subscribe(text=>{
      if(!text){log.replaceChildren();length=0;return}
      const follow=log.scrollHeight-log.clientHeight-log.scrollTop<=3
      const chunk=String(text).slice(-262144)
      if(this.dataset.mode==='snapshot'){
        log.textContent=chunk
        if(follow)log.scrollTop=log.scrollHeight
        return
      }
      log.appendChild(document.createTextNode(chunk))
      length+=chunk.length
      while(log.childNodes.length>1000 || length>262144){
        length-=log.firstChild!.textContent!.length
        log.firstChild!.remove()
      }
      if(follow)log.scrollTop=log.scrollHeight
    })
    return ()=>unsubscribe()
  }
}

export const customComponents=new Map<string,CustomComponentDescription>()
function register(name:string,component:CustomElementConstructor){
  const element='emu-'+name
  if(!customElements.get(element))customElements.define(element,component)
  customComponents.set('emu.'+name,{element})
}
register('code-editor',PluginEditor)
register('console',PluginConsole)
register('command',PluginCommand)
