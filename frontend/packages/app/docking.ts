import {computed,nextTick,onBeforeUnmount,onMounted,ref,watch,type ComputedRef} from 'vue'
import {debugFontSize} from './preferences'

type Group={tabs:string[],active:string}
type Branch={axis:'x'|'y',ratio:number,a:Tree,b:Tree}
type Tree=Group|Branch
type Rect={x:number,y:number,w:number,h:number}
type Pane=Rect & {group:Group}
type Bar=Rect & {branch:Branch,bounds:Rect}
type Side='left'|'right'|'top'|'bottom'
type Drop={group:Group,side?:Side,before?:string}
const gap=7,minWidth=245,minHeight=165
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
  if('tabs' in tree)return {w:minWidth,h:minHeight}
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

export function useDock(tabs:ComputedRef<string[]>,ready:()=>boolean){
  const host=ref<HTMLElement>()
  const bounds=ref({x:0,y:0,w:0,h:0})
  const active=ref('watch')
  const recent:string[]=[]
  function remember(tab:string){
    const i=recent.indexOf(tab)
    if(i!==-1)recent.splice(i,1)
    recent.unshift(tab)
  }
  const opened=ref(new Set(['watch']))
  const fresh=():Group=>({tabs:[...tabs.value],active:'watch'})
  const tree=ref<Tree>(fresh())
  const key=computed(()=>'casioemu.dock.v1.'+tabs.value.join('.'))
  function save(){
    if(!ready())return
    try{localStorage.setItem(key.value,JSON.stringify({tree:tree.value,active:active.value}))}catch{}
  }
  watch([tabs,ready],()=>{
    tree.value=fresh()
    active.value='watch'
    recent.length=0
    remember('watch')
    if(!ready())return
    try{
      const data=JSON.parse(localStorage.getItem(key.value)||'null')
      const remaining=new Set(tabs.value)
      if(data&&valid(data.tree,remaining)&&!remaining.size&&groups(data.tree).some(g=>g.active===data.active)){
        tree.value=data.tree
        active.value=data.active
      }
    }catch{}
  },{immediate:true})
  const compact=computed(()=>'axis' in tree.value&&!fits(tree.value,bounds.value))
  const layout=computed(()=>{
    const panes:Pane[]=[],bars:Bar[]=[]
    // A narrow window temporarily presents one strip without overwriting its splits.
    geometry(compact.value?{tabs:groups(tree.value).flatMap(g=>g.tabs),active:active.value}:tree.value,bounds.value,panes,bars)
    return {panes,bars}
  })
  const visible=computed(()=>new Map(layout.value.panes.map(p=>[p.group.active,p])))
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
  })
  onBeforeUnmount(()=>observer.disconnect())
  function switchTab(tab:string){
    const group=groups(tree.value).find(g=>g.tabs.includes(tab))
    if(!group)return
    remember(group.active)
    remember(tab)
    active.value=group.active=tab
    opened.value.add(tab)
    save()
    void nextTick(()=>reveal(tab))
  }
  function focus(tab:string){
    if(active.value!==tab&&visible.value.has(tab)){active.value=tab;save()}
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
    let next=tree.value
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
    if(action==='reset'||action==='merge'){
      tree.value={tabs:action==='reset'?[...tabs.value]:groups(tree.value).flatMap(g=>g.tabs),active:group.active}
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
    el.onpointermove=e=>{
      const delta=(axis==='x'?e.clientX:e.clientY)-start
      bar.branch.ratio=Math.min(max,Math.max(min,n+delta))/size
    }
    el.onlostpointercapture=()=>{el.onpointermove=null;el.onlostpointercapture=null;save()}
  }
  return {host,layout,visible,active,opened,compact,switchTab,focus,command,resize,
    dragged,preview,start,over,finishDrop,clearDrag,canSplit}
}
