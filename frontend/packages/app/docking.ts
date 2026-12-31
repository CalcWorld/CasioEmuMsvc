import {windowStackKey} from './debugWindows'
import {computed,inject,nextTick,onBeforeUnmount,onMounted,reactive,ref,watch,type ComputedRef} from 'vue'
import {debugBarScale,debugFontSize} from './preferences'

type Group={tabs:string[],active:string}
type Branch={axis:'x'|'y',ratio:number,a:Tree,b:Tree}
type Tree=Group|Branch
type Rect={x:number,y:number,w:number,h:number}
type Pane=Rect & {group:Group}
type Bar=Rect & {branch:Branch,bounds:Rect}
type Side='left'|'right'|'top'|'bottom'
type Drop={group:Group,side?:Side,before?:string}
const gap=7
const paneMin=computed(()=>({
  w:Math.round(28+217*debugFontSize.value/13),
  h:Math.round(30+120*debugFontSize.value/13)
}))
type Floating=Rect & {tab:string,anchor:string,folded?:boolean}
function fitFloat(rect:Rect,viewport:Rect,folded=false){
  const w=Math.min(viewport.w,Math.max(paneMin.value.w,rect.w))
  const h=Math.min(viewport.h,Math.max(paneMin.value.h,rect.h))
  const visibleHeight=folded?Math.round(40*debugBarScale.value)+2:h
  return {w,h,x:Math.max(0,Math.min(viewport.w-w,rect.x)),y:Math.max(viewport.y,Math.min(viewport.y+viewport.h-visibleHeight,rect.y))}
}
export const stripHeight=computed(()=>Math.round(46*debugFontSize.value/13))
function groups(tree:Tree):Group[]{
  return 'tabs' in tree?[tree]:[...groups(tree.a),...groups(tree.b)]
}
function replace(tree:Tree,from:Group,to:Tree|null):Tree|null{
  if('tabs' in tree)return tree===from?to:tree
  const a=replace(tree.a,from,to),b=replace(tree.b,from,to)
  return a&&b?{...tree,a,b}:a||b
}
function minimum(tree:Tree):{w:number,h:number}{
  if('tabs' in tree)return paneMin.value
  const a=minimum(tree.a),b=minimum(tree.b)
  return tree.axis==='x'?{w:a.w+b.w+gap,h:Math.max(a.h,b.h)}:{h:a.h+b.h+gap,w:Math.max(a.w,b.w)}
}
function limits(branch:Branch,r:Rect){
  const dim=branch.axis==='x'?'w':'h'
  const size=r[dim]-gap
  return {size,min:minimum(branch.a)[dim],max:size-minimum(branch.b)[dim]}
}
function geometry(tree:Tree,r:Rect,panes:Pane[],bars:Bar[]){
  if('tabs' in tree){panes.push({...r,group:tree});return}
  const {size,min,max}=limits(tree,r)
  const n=Math.max(min,Math.min(max,Math.round(size*tree.ratio)))
  const axis=tree.axis,dim=axis==='x'?'w':'h'
  geometry(tree.a,{...r,[dim]:n},panes,bars)
  bars.push({...r,[axis]:r[axis]+n,[dim]:gap,branch:tree,bounds:r})
  geometry(tree.b,{...r,[axis]:r[axis]+n+gap,[dim]:size-n},panes,bars)
}
export function position(r:Rect,head=0){
  return {left:r.x+'px',top:r.y+'px',width:r.w+'px',height:head?head+'px':r.h+'px'}
}
function fits(tree:Tree,r:Rect){
  const m=minimum(tree)
  return r.w>=m.w&&r.h>=m.h
}
function valid(tree:Tree,remaining:Set<string>,depth=0):boolean{
  if(!tree||depth>24)return false
  if('tabs' in tree)return Array.isArray(tree.tabs)&&tree.tabs.includes(tree.active)&&tree.tabs.every(t=>remaining.delete(t))
  return ['x','y'].includes(tree.axis)&&Number.isFinite(tree.ratio)&&tree.ratio>0&&tree.ratio<1&&
    valid(tree.a,remaining,depth+1)&&valid(tree.b,remaining,depth+1)
}

export function useDock(tabs:ComputedRef<string[]>,ready:()=>boolean,standalone:boolean){
  const host=ref<HTMLElement>()
  const bounds=ref({x:0,y:0,w:0,h:0})
  const active=ref('watch')
  // Floating-window focus must not change which docked tool is displayed
  // when the split tree temporarily collapses to one strip.
  const dockActive=ref('watch')
  const recent:string[]=[]
  function remember(tab:string){
    const i=recent.indexOf(tab)
    if(i!==-1)recent.splice(i,1)
    recent.unshift(tab)
  }
  const opened=ref(new Set(['watch']))
  const fresh=():Group=>({tabs:[...tabs.value],active:'watch'})
  const tree=ref<Tree>(fresh())
  const floats=ref<Floating[]>([])
  const windows=inject(windowStackKey)!
  watch(()=>floats.value.map(p=>p.tab),tabs=>windows.sync(tabs))
  function folded(tab:string){return !!floats.value.find(p=>p.tab===tab)?.folded}
  function toggleFold(tab:string){
    const p=floats.value[floatIndex(tab)]
    p.folded=!p.folded
    save()
  }
  const viewport=ref({x:0,y:0,w:0,h:0})
  function fitViewport(){
    const y=standalone?0:44
    const view=window.visualViewport
    viewport.value={x:0,y,w:innerWidth,h:Math.max(1,(view?.scale===1?view.height:innerHeight)-y)}
  }
  fitViewport()
  const key=computed(()=>'casioemu.dock.v1.'+tabs.value.join('.'))
  function save(){
    if(!ready())return
    try{localStorage.setItem(key.value,JSON.stringify({tree:tree.value,active:active.value,dockActive:dockActive.value,floats:floats.value}))}catch{}
  }
  function restore(){
    if(!ready())return false
    try{
      // Keep the layout for the current orientation on first load, then share it.
      const legacyKey=key.value+'.portrait'
      const portrait=localStorage.getItem(legacyKey)
      const wide=localStorage.getItem(key.value)
      const data=JSON.parse((innerHeight>innerWidth?portrait??wide:wide??portrait)??'null')
      const remaining=new Set(tabs.value)
      const list:Floating[]=data?.floats??[]
      if(data && valid(data.tree,remaining) && Array.isArray(list) &&
        list.every(p=>[p.x,p.y,p.w,p.h].every(Number.isFinite)&&remaining.delete(p.tab)) &&
        !remaining.size && (groups(data.tree).some(g=>g.active===data.active)||list.some(p=>p.tab===data.active))){
        tree.value=data.tree
        floats.value=list
        for(const p of list)opened.value.add(p.tab)
        active.value=data.active
        const all=groups(tree.value)
        dockActive.value=all.find(g=>g.active===data.dockActive)?.active??all.find(g=>g.active===data.active)?.active??all[0].active
        windows.sync(list.map(p=>p.tab))
        const owner=list.some(p=>p.tab===data.active)?data.active:''
        windows.raise(owner)
        windows.activate(owner)
        if(portrait!==null){
          save()
          localStorage.removeItem(legacyKey)
        }
        return true
      }
    }catch{}
    return false
  }
  watch([tabs,ready],()=>{
    tree.value=fresh()
    floats.value=[]
    active.value=dockActive.value='watch'
    recent.length=0
    remember('watch')
    restore()
  },{immediate:true})
  // Adapt split directions for display without overwriting the user's layout.
  const fitted=computed<Tree>(()=>{
    if(fits(tree.value,bounds.value)||!('axis' in tree.value)||!bounds.value.w||!bounds.value.h)return tree.value
    const rotate=(t:Tree):Tree=>'tabs' in t?t:{...t,axis:t.axis==='x'?'y':'x',a:rotate(t.a),b:rotate(t.b)}
    const rotated=rotate(tree.value)
    if(fits(rotated,bounds.value))return reactive(rotated)
    // A mixed grid may need one column on a phone, or one row in landscape.
    const panes=groups(tree.value)
    const axis=bounds.value.w>=bounds.value.h?'x':'y'
    const line=panes.slice(0,-1).reduceRight<Tree>((b,a,i)=>({axis,a,b,ratio:1/(panes.length-i)}),panes.at(-1)!)
    return fits(line,bounds.value)?reactive(line):tree.value
  })
  const compact=computed(()=>'axis' in fitted.value&&!fits(fitted.value,bounds.value))
  const layout=computed(()=>{
    const panes:Pane[]=[],bars:Bar[]=[]
    // A narrow window temporarily presents one strip without overwriting its splits.
    let root=fitted.value
    if(compact.value){
      const all=groups(root)
      root={tabs:all.flatMap(g=>g.tabs),active:all.find(g=>g.active===dockActive.value)?.active??all[0].active}
    }
    geometry(root,bounds.value,panes,bars)
    return {panes,bars}
  })
  const visible=computed(()=>{
    const map=new Map<string,Rect>(layout.value.panes.map(p=>[p.group.active,p]))
    for(const p of floats.value)map.set(p.tab,fitFloat(p,viewport.value,p.folded))
    return map
  })
  function floatIndex(tab:string){return floats.value.findIndex(p=>p.tab===tab)}
  function detach(tab:string,point?:{x:number,y:number}){
    const src=groups(tree.value).find(g=>g.tabs.includes(tab))
    if(!src)return
    const rest=src.tabs.filter(t=>t!==tab)
    const anchor=src.active===tab?recent.find(t=>rest.includes(t))??rest[0]:src.active
    const next=replace(tree.value,src,rest.length?{tabs:rest,active:anchor}:null)
    if(!next)return
    tree.value=next
    if(!groups(next).some(g=>g.active===dockActive.value))dockActive.value=anchor??groups(next)[0].active
    const offset=12+(floats.value.length%6)*32
    const v=viewport.value
    const w=Math.min(360,v.w*.86),h=Math.min(380,v.h*.46)
    const rect=fitFloat({x:point?point.x-w/2:offset,y:point?point.y-16:v.y+offset,w,h},v)
    floats.value.push({...rect,tab,anchor:anchor??groups(next)[0].active})
    windows.raise(tab)
    windows.activate(tab)
    active.value=tab
    opened.value.add(tab)
    save()
  }
  function closeWindow(tab:string){
    const [item]=floats.value.splice(floatIndex(tab),1)
    const all=groups(tree.value)
    const group=all.find(g=>g.tabs.includes(item.anchor))??all[0]
    group.tabs.splice(group.tabs.indexOf(item.anchor)+1,0,tab)
    switchTab(tab)
  }
  function dragFloat(event:PointerEvent,tab:string,size=false){
    if(event.button!==0)return
    const el=event.currentTarget as HTMLElement
    const item=floats.value[floatIndex(tab)]
    const start=visible.value.get(tab)!
    el.setPointerCapture(event.pointerId)
    el.onpointermove=e=>{
      if(e.pointerId!==event.pointerId)return
      const dx=e.clientX-event.clientX,dy=e.clientY-event.clientY
      const r=size?{...start,w:Math.min(viewport.value.w-start.x,start.w+dx),
        h:Math.min(viewport.value.h+viewport.value.y-start.y,start.h+dy)}:
        {...start,x:start.x+dx,y:start.y+dy}
      Object.assign(item,fitFloat(r,viewport.value,item.folded))
    }
    el.onlostpointercapture=()=>{el.onpointermove=null;el.onlostpointercapture=null;save()}
  }
  function reveal(tab:string){
    const button=document.getElementById('tab-'+tab)
    const strip=button?.parentElement
    if(!strip||!button)return
    const a=button.getBoundingClientRect(),b=strip.getBoundingClientRect()
    if(a.left<b.left)strip.scrollLeft+=a.left-b.left
    else if(a.right>b.right)strip.scrollLeft+=a.right-b.right
  }
  watch([()=>layout.value.panes.map(p=>p.group.active),stripHeight],([ids])=>{
    for(const id of ids)opened.value.add(id)
    void nextTick(()=>ids.forEach(reveal))
  },{immediate:true})
  const observer=new ResizeObserver(([entry])=>{
    bounds.value={x:0,y:0,w:Math.floor(entry.contentRect.width),h:Math.floor(entry.contentRect.height)}
  })
  onMounted(()=>{
    const el=host.value!
    bounds.value={x:0,y:0,w:el.clientWidth,h:el.clientHeight}
    observer.observe(el)
    window.addEventListener('resize',fitViewport)
    document.addEventListener('dragover',outside)
    document.addEventListener('drop',outside)
    window.visualViewport?.addEventListener('resize',fitViewport)
  })
  onBeforeUnmount(()=>{
    observer.disconnect()
    window.removeEventListener('resize',fitViewport)
    document.removeEventListener('dragover',outside)
    document.removeEventListener('drop',outside)
    window.visualViewport?.removeEventListener('resize',fitViewport)
  })
  function switchTab(tab:string){
    if(floatIndex(tab)>=0){
      if(folded(tab))toggleFold(tab)
      focus(tab)
      return
    }
    const group=groups(tree.value).find(g=>g.tabs.includes(tab))
    if(!group)return
    remember(group.active)
    remember(tab)
    active.value=dockActive.value=group.active=tab
    windows.activate('')
    opened.value.add(tab)
    save()
    void nextTick(()=>reveal(tab))
  }
  function focus(tab:string){
    if(!visible.value.has(tab))return
    const floating=floatIndex(tab)>=0
    if(floating)windows.raise(tab)
    windows.activate(floating?tab:'')
    if(active.value!==tab||!floating&&dockActive.value!==tab){
      active.value=tab
      if(!floating)dockActive.value=tab
      save()
    }
  }
  function move(tab:string,target:Drop){
    const src=groups(tree.value).find(g=>g.tabs.includes(tab))
    const {group,side,before}=target
    if(!src||compact.value||before===tab||src===group&&side&&src.tabs.length===1)return
    const rest=src.tabs.filter(t=>t!==tab)
    const dest={tabs:src===group?rest:[...group.tabs],active:group.active}
    const fallback=src.active!==tab?src.active:
      recent.find(t=>rest.includes(t))??rest[Math.min(src.tabs.indexOf(tab),rest.length-1)]
    if(src===group&&side)dest.active=fallback
    let next=fitted.value
    if(src!==group){
      next=replace(next,src,rest.length?{tabs:rest,active:fallback}:null)!
    }
    let node:Tree=dest
    if(side){
      const first=side==='left'||side==='top'
      const single={tabs:[tab],active:tab}
      node={axis:side==='left'||side==='right'?'x':'y',ratio:.5,a:first?single:dest,b:first?dest:single}
    }else{
      dest.tabs.splice(before?dest.tabs.indexOf(before):dest.tabs.length,0,tab)
      dest.active=tab
    }
    next=replace(next,group,node)!
    if('axis' in next&&!fits(next,bounds.value))return
    tree.value=next
    switchTab(tab)
  }
  function command(group:Group,event:Event){
    const select=event.target as HTMLSelectElement
    const action=select.value
    select.value=''
    if(action==='float')return detach(group.active)
    if(action==='reset'||action==='merge'){
      tree.value={tabs:action==='reset'?[...tabs.value]:groups(tree.value).flatMap(g=>g.tabs).concat(floats.value.map(p=>p.tab)),active:group.active}
      floats.value=[]
      switchTab(group.active)
    }else if(action)move(group.active,{group,side:action as Side})
  }
  const dragged=ref('')
  const preview=ref<Rect>()
  let drop:Drop|undefined
  function start(event:DragEvent,tab:string){
    dragged.value=tab
    event.dataTransfer!.effectAllowed='move'
    event.dataTransfer!.setData('application/x-debug-tab',tab)
  }
  function outside(event:DragEvent){
    if(!dragged.value||host.value?.contains(event.target as Node))return
    event.preventDefault()
    if(event.type==='drop'){
      detach(dragged.value,{x:event.clientX,y:event.clientY})
      clearDrag()
    }
  }
  function over(event:DragEvent){
    if(!dragged.value||compact.value)return
    event.preventDefault()
    const rect=host.value!.getBoundingClientRect()
    const x=event.clientX-rect.left,y=event.clientY-rect.top
    const pane=layout.value.panes.find(p=>x>=p.x&&x<p.x+p.w&&y>=p.y&&y<p.y+p.h)
    preview.value=drop=undefined
    if(!pane)return
    const {group}=pane
    if(y<pane.y+stripHeight.value){
      const strip=document.getElementById('tab-'+group.active)!.parentElement!
      const edges=strip.getBoundingClientRect()
      if(event.clientX<edges.left+20)strip.scrollLeft-=18
      else if(event.clientX>edges.right-20)strip.scrollLeft+=18
      const buttons=Array.from(strip.querySelectorAll('button')).filter(b=>b.id!=='tab-'+dragged.value)
      const before=buttons.find(b=>event.clientX<b.getBoundingClientRect().left+b.offsetWidth/2)
      const edge=before?.getBoundingClientRect().left??buttons.at(-1)?.getBoundingClientRect().right??event.clientX
      drop={group,before:before?.id.slice(4)}
      preview.value={x:Math.min(pane.x+pane.w-4,Math.max(pane.x,edge-rect.left-2)),y:pane.y,w:4,h:stripHeight.value-2}
      return
    }
    const dx=(x-pane.x)/pane.w,dy=(y-pane.y-stripHeight.value)/(pane.h-stripHeight.value)
    const side=dx<.24?'left':dx>.76?'right':dy<.25?'top':dy>.75?'bottom':undefined
    if(group.tabs.includes(dragged.value)&&(!side||group.tabs.length===1))return
    if(side&&!canSplit(pane,side)&&!groups(tree.value).some(g=>g.tabs.length===1&&g.active===dragged.value))return
    drop={group,side}
    const w=side==='left'||side==='right'?pane.w/2:pane.w
    const h=side==='top'||side==='bottom'?pane.h/2:pane.h
    preview.value={x:pane.x+(side==='right'?w:0),y:pane.y+(side==='bottom'?h:0),w,h}
  }
  function clearDrag(){dragged.value='';drop=preview.value=undefined}
  function finishDrop(event:DragEvent){
    if(!dragged.value)return
    event.preventDefault()
    if(drop)move(dragged.value,drop)
    clearDrag()
  }
  function canSplit(p:Pane,side:Side){
    const {w:minWidth,h:minHeight}=paneMin.value
    return p.w>=minWidth && p.h>=minHeight && (side==='left'||side==='right'?p.w>=2*minWidth+gap:p.h>=2*minHeight+gap)
  }
  function resize(event:PointerEvent,bar:Bar){
    if(event.button!==0)return
    const el=event.currentTarget as HTMLElement
    el.setPointerCapture(event.pointerId)
    const axis=bar.branch.axis
    const start=axis==='x'?event.clientX:event.clientY
    const n=bar[axis]-bar.bounds[axis]
    const {min,max,size}=limits(bar.branch,bar.bounds)
    const displayed=fitted.value
    el.onpointermove=e=>{
      const delta=(axis==='x'?e.clientX:e.clientY)-start
      tree.value=displayed
      bar.branch.ratio=Math.min(max,Math.max(min,n+delta))/size
    }
    el.onlostpointercapture=()=>{el.onpointermove=null;el.onlostpointercapture=null;save()}
  }
  return {floats,floatIndex,closeWindow,dragFloat,folded,toggleFold,layer:windows.layer,windowActive:windows.active,host,layout,visible,active,opened,compact,switchTab,focus,command,resize,
    dragged,preview,start,over,finishDrop,clearDrag,canSplit}
}
