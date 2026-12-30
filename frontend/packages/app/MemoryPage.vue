<script setup lang="ts">
import {computed,ref,shallowRef,watch,nextTick,onMounted,onBeforeUnmount} from 'vue'
import {address,hex,useActions,useStream,useHighlights,type Jump,type Panel} from './debug'
import type {Space,LiveData} from '../sdk'
import VirtualRows from './VirtualRows.vue'
import MemoryRow from './MemoryRow.vue'
import {memoryCellClasses,type MemoryCell} from './memory-cells'
import {preference} from './preferences'
import {t} from './i18n'
const p=defineProps<Panel & {space:Space,execution?:LiveData['position'],jump?:Jump,stack?:number}>()
const emit=defineEmits<{go:[string,number,string?,boolean?]}>()
const [name,,,bits,mapped]=p.space
// Display preferences belong to each memory space (stack is a separate view),
// not to the current instance, address or edit session.
const types=['Uint8','Int8','Uint16','Int16','Uint32','Int32','BigUint64','BigInt64','Float32','Float64']
const pref='debug.memory.'+(p.stack!==undefined?'stack.':'')+name+'.'
const toggle=(key:string,fallback:boolean)=>preference(pref+key,raw=>raw==='true'?true:raw==='false'?false:fallback)
const cols=preference(pref+'cols',raw=>{
  const n=Number(raw)
  return Number.isInteger(n)&&n>=4&&n<=32?n:innerWidth<520?8:16
})
const ascii=toggle('ascii',innerWidth>=520),grey=toggle('grey',true),upper=toggle('upper',true)
const hexii=toggle('hexii',false),preview=toggle('preview',true),little=toggle('little',true)
const type=preference(pref+'type',raw=>raw&&types.includes(raw)?raw:'Uint8'),options=ref(false)
const input=ref(''),draft=ref(''),editing=ref(-1),menu=ref(false)
const grid=ref<InstanceType<typeof VirtualRows>>(),editor=ref<HTMLInputElement>()
const view=ref<HTMLElement>(),menuButton=ref<HTMLButtonElement>(),menuBox=ref<HTMLElement>()
const menuStyle=ref<Record<string,string>>({})
let movingEditor=false,waitingValue=false,dirty=false,composing=false,compositionDone=false,compositionVersion=0
let pendingAddress:number|undefined
const base=ref(p.space[1]),sel=ref(base.value),first=ref(0),capacity=ref(0)
const end=computed(()=>Math.min(p.space[1]+p.space[2],base.value+(p.stack??p.space[2])))
const total=computed(()=>Math.ceil((end.value-base.value)/cols.value))
const start=computed(()=>base.value+first.value*cols.value)
const canWrite=computed(()=>p.frame.paused||p.caps.liveMemory)
const page=shallowRef<LiveData['memory'] & {at:number}>()
// RAM heat has wall-clock expiry even at a breakpoint. Register highlights
// intentionally still preserve the last step on pause.
const changed=useHighlights<number>(()=>false,1000)
const display=(n:number)=>upper.value?hex(n,bits/4):hex(n,bits/4).toLowerCase()
const char=(b:number)=>b>=32&&b<127?String.fromCharCode(b):'.'
const show=(v:number)=>!hexii.value?display(v):v===0?'  ':v===255?'##':char(v)==='.'?display(v):'.'+char(v)
// Match GetCommonMemLabels declaration order, independent of the viewport.
const spans=computed(()=>p.symbols.filter(l=>
  mapped?l[0]==='Ram'||(l[0]==='SFR'&&l[2]<=512):name==='Rom'&&l[0]==='Code'
).map((l,i)=>{
  const from=mapped?l[1]:romOffset(l[1])
  return {from,end:from+(mapped?l[2]:2),label:l[3],alternate:i%2===1}
}))
function romOffset(addr:number){
  if(p.caps.unit==='word')return addr*2
  if(addr>=0x70000&&addr<0x72000&&p.space[2]===0x60000)return addr-0x12000
  return addr
}
const symbol=(a:number)=>spans.value.find(l=>l.from<=a&&a<l.end)
function byte(a:number){
  const r=page.value
  return r?.data[a-r.at]
}
const pointers=computed(()=>{
  const r=page.value,marks=new Map<number,string>()
  function mark(a:number,label:string){
    const old=marks.get(a)
    marks.set(a,old?old+' · '+label:label)
  }
  if(r&&mapped){
    if(r.sp!==undefined)mark(r.sp,'SP')
    if(r.cursor!==undefined)mark(r.cursor,'▏')
  }
  if(p.execution){
    const r=p.execution
    const shift=name==='Flash'&&!p.caps.advanced?0x80000:0
    if(r.lr!==undefined)mark(romOffset(r.lr)-shift,'LR')
    mark(romOffset(r.pc)-shift,'PC')
  }
  return marks
})
const number=computed(()=>{
  const r=page.value
  if(!r)return '—'
  const pos=sel.value-r.at,len=Number(type.value.match(/\d+/)?.[0])/8
  if(pos<0||pos+len>r.data.length)return '—'
  const view=new DataView(r.data.buffer,r.data.byteOffset,r.data.byteLength)
  const bytes=Array.from(r.data.slice(pos,pos+len))
  if(little.value)bytes.reverse()
  return String(Reflect.get(view,'get'+type.value).call(view,pos,little.value))+'  ·  '+bytes.map(v=>hex(v)).join('')+'  ·  '+bytes.map(v=>v.toString(2).padStart(8,'0')).join(' ')
})
// Keep an overlapping read window around the visible cells. Never bind a
// response to the current offset; its original address travels with it.
const windowSize=computed(()=>Math.min(4096,Math.max(512,(capacity.value+3)*cols.value*3)))
const {act,error}=useActions()
const windowRange=shallowRef<[string,number,number]>()
let scheduled=0
useStream(p.client,'memory',()=>p.focused?60:30,()=>p.visible?windowRange.value:undefined,(r,[,at])=>{
  const previous=page.value,marks=changed.value
  let diff:Map<number,number>|undefined
  // Only clone the highlight map when a value actually changes or leaves the
  // overlapping read window. New addresses are not writes.
  if(previous){
    const now=performance.now(),from=Math.max(at,previous.at)
    const to=Math.min(at+r.data.length,previous.at+previous.data.length)
    for(let a=from;a<to;a++)if(r.data[a-at]!==previous.data[a-previous.at]){
      (diff??=new Map(marks)).set(a,now)
    }
    if(previous.at!==at||previous.data.length!==r.data.length){
      for(const a of marks.keys())if(a<at||a>=at+r.data.length)(diff??=new Map(marks)).delete(a)
    }
  }
  if(diff)changed.value=diff
  page.value={...r,at}
  if(waitingValue&&editing.value>=0){
    const value=byte(editing.value)
    if(value!==undefined){waitingValue=false;if(!dirty){draft.value=display(value);selectText()}}
  }
},error)
function updateRange(){
  scheduled=0
  if(!capacity.value)return
  const length=windowSize.value
  const at=Math.max(base.value,Math.min(start.value-Math.floor(length/3),end.value-length))
  const count=Math.min(end.value-at,length)
  if(count<=0)windowRange.value=undefined
  else if(windowRange.value?.[1]!==at||windowRange.value[2]!==count)windowRange.value=[name,at,count]
}
function ensure(){
  const range=windowRange.value,margin=Math.floor(windowSize.value/6)
  if(!range || Math.max(base.value,start.value-margin)<range[1] ||
      Math.min(end.value,start.value+(capacity.value+2)*cols.value+margin)>range[1]+range[2]){
    if(!scheduled)scheduled=requestAnimationFrame(updateRange)
  }
}
onBeforeUnmount(()=>cancelAnimationFrame(scheduled))
watch(start,ensure)
watch([base,capacity,end,cols],updateRange,{immediate:true})
const selectedRow=computed(()=>Math.floor((sel.value-base.value)/cols.value))
const selectedCell=computed(()=>rows.value.get(selectedRow.value)?.[(sel.value-base.value)%cols.value])
const tabEntry=computed(()=>selectedCell.value?undefined:start.value)
const editorStyle=computed(()=>({
  left:'calc(16px + '+(5+((sel.value-base.value)%cols.value)*3)+'ch)',
  top:(selectedRow.value-first.value)*24+'px'
}))
function selectText(){
  void nextTick(()=>{
    const el=editor.value
    if(el&&el===document.activeElement){el.select()
      // Bring the active byte horizontally into view without changing the
      // layout viewport or asking the OS to refocus the text field.
      const port=el.parentElement!,r=el.getBoundingClientRect(),v=port.getBoundingClientRect()
      const scale=port.offsetWidth?v.width/port.offsetWidth:1
      const left=v.left+(port.querySelector('.mem-row b')?.getBoundingClientRect().width??0)
      if(r.right>v.right)port.scrollLeft+=(r.right-v.right)/scale
      else if(r.left<left)port.scrollLeft-=(left-r.left)/scale
    }
  })
}
function beginEdit(a:number){
  editing.value=a
  pendingAddress=undefined
  dirty=false;composing=false;compositionDone=false;++compositionVersion
  const value=byte(a)
  waitingValue=value===undefined
  draft.value=value===undefined?'':display(value)
  selectText()
}
function leave(){
  if(movingEditor)return
  if(composing)finish(editing.value)
  if(editor.value===document.activeElement)editor.value.blur()
  else if(editing.value>=0)finish(editing.value)
}
function move(a:number,focus=false){
  if(a<base.value||a>=end.value){error.value='Web.Invalid';return}
  const row=Math.floor((a-base.value)/cols.value)
  const keep=focus&&editor.value===document.activeElement
  // The IME owns the shared input until it confirms or cancels the text.
  if(keep&&composing){pendingAddress=a===editing.value?undefined:a;return}
  if(!focus)leave()
  else if(keep&&editing.value!==a){finish(editing.value,false);beginEdit(a)}
  movingEditor=keep
  try{
    sel.value=a;menu.value=false
    if(grid.value)grid.value.reveal(row,!focus)
    else first.value=row
  }finally{movingEditor=false}
  if(focus){
    void nextTick(()=>{
      const el=editor.value
      if(p.visible&&sel.value===a&&el&&el!==document.activeElement)el.focus({preventScroll:true})
    })
  }
  ensure()
}
watch(()=>p.jump,j=>{if(!p.stack&&j?.space===name)move(j.address)},{immediate:true})
watch([()=>p.space[1],editing],([a,edit])=>{
  if(p.stack&&edit<0&&base.value!==a){
    const offset=sel.value-base.value
    base.value=a;sel.value=Math.min(end.value-1,a+offset)
  }
})
watch(cols,(n,old)=>grid.value?.reveal(Math.floor(first.value*old/n),true))
watch(canWrite,()=>{editing.value=-1;dirty=false;leave()})
watch(()=>p.visible,visible=>{if(!visible){menu.value=false;leave()}},{flush:'sync'})
function select(){
  menu.value=false
  beginEdit(sel.value)
}
function finish(a:number,endEdit=true){
  if(editing.value!==a||a<0)return
  if(composing)dirty=false
  if(endEdit){pendingAddress=undefined;editing.value=-1;waitingValue=false;composing=false;++compositionVersion}
  const text=draft.value.replace(/[^a-f0-9]/gi,'')
  if(!dirty||!canWrite.value||!text||Number.parseInt(text,16)===byte(a))return
  void act(()=>p.client.tool('poke',name,a,address(text,(1<<bits)-1)))
  dirty=false
}
function key(e:KeyboardEvent){
  if(composing||e.isComposing||e.keyCode===229)return
  const a=sel.value
  const delta:Record<string,number>={ArrowUp:-cols.value,ArrowDown:cols.value,ArrowLeft:-1,ArrowRight:1,Enter:1,
    PageDown:capacity.value*cols.value,PageUp:-capacity.value*cols.value,Home:base.value-a,End:end.value-1-a,
    Tab:e.shiftKey?-1:1}
  if(e.key==='Escape'){
    if(menu.value){menu.value=false;e.preventDefault();return}
    editing.value=-1;dirty=false;editor.value?.blur();return
  }
  if(!(e.key in delta))return
  const next=a+delta[e.key]
  if(e.key==='Tab'&&(next<base.value||next>=end.value))return
  e.preventDefault()
  move(Math.min(end.value-1,Math.max(base.value,next)),true)
}
function updateDraft(el:HTMLInputElement,destination?:number){
  if(editing.value<0||!canWrite.value)return
  dirty=true;waitingValue=false
  draft.value=el.value=el.value.replace(/[^a-f0-9]/gi,'').slice(0,bits/4)
  const a=editing.value
  if(destination!==undefined)move(destination,true)
  else if(draft.value.length===bits/4){
    if(a+1<end.value)move(a+1,true)
    else leave()
  }
}
function edit(e:Event){
  if(editing.value<0||!canWrite.value)return
  const el=e.target as HTMLInputElement
  if(composing||(e instanceof InputEvent&&e.isComposing)){
    composing=true;draft.value=el.value;dirty=false;waitingValue=false;return
  }
  // Some IMEs send one more composition input after compositionend.
  if(compositionDone&&e instanceof InputEvent&&/Composition/i.test(e.inputType)){el.value=draft.value;return}
  compositionDone=false;updateDraft(el)
}
function compositionStart(){composing=true;compositionDone=false;++compositionVersion}
function compositionEnd(e:CompositionEvent){
  if(!composing)return
  composing=false
  const destination=pendingAddress
  pendingAddress=undefined
  if(editing.value<0||!canWrite.value)return
  if(e.data===''){
    beginEdit(editing.value)
    if(destination!==undefined)move(destination,true)
    compositionDone=true
    return
  }
  const el=e.target as HTMLInputElement
  draft.value=el.value;dirty=true;waitingValue=false
  const version=compositionVersion
  // Consume the completed composition exactly once, after its final input
  // event; navigating must never move an unfinished composition to a new byte.
  compositionDone=true
  queueMicrotask(()=>{
    if(version===compositionVersion&&el===document.activeElement){updateDraft(el,destination);compositionDone=true}
  })
}

function placeMenu(){
  const el=view.value,anchor=menuButton.value,popup=menuBox.value
  if(!menu.value||!el||!el.offsetWidth||!anchor||!popup)return
  const r=el.getBoundingClientRect(),a=anchor.getBoundingClientRect()
  const scale=r.width/el.offsetWidth
  const clip=el.closest('[role=tabpanel]')?.getBoundingClientRect()??r
  const top=Math.max(0,(clip.top-r.top)/scale)
  const viewport=window.visualViewport
  const visibleHeight=viewport?.scale===1?viewport.height:innerHeight
  const bottom=Math.min(el.clientHeight,(Math.min(clip.bottom,visibleHeight)-r.top)/scale)
  const clamp=(n:number)=>Math.min(bottom,Math.max(top,n))
  const anchorTop=clamp((a.top-r.top)/scale),anchorBottom=clamp((a.bottom-r.top)/scale)
  const width=Math.min(260,Math.max(0,el.clientWidth-8)),left=Math.max(4,Math.min(el.clientWidth-width-4,(a.left-r.left)/scale))
  const above=Math.max(0,anchorTop-top-8),below=Math.max(0,bottom-anchorBottom-8)
  const down=below>=above||popup.scrollHeight<=below
  const height=Math.min(popup.scrollHeight,down?below:above)
  menuStyle.value={width:width+'px',maxHeight:height+'px',left:(left+el.scrollLeft)+'px',
    top:(el.scrollTop+(down?anchorBottom+4:anchorTop-height-4))+'px'}
}
function toggleMenu(e:MouseEvent){
  menu.value=!menu.value
  if(menu.value&&e.detail===0)void nextTick(()=>menuBox.value?.querySelector<HTMLButtonElement>('button')?.focus())
}
function contextMenu(a:number){
  if(a!==sel.value){leave();sel.value=a}
  menu.value=true
}
function outside(e:Event){
  if(menu.value&&e.target instanceof Node&&!menuButton.value?.contains(e.target)&&!menuBox.value?.contains(e.target))menu.value=false
}
function dismissMenu(){
  const restore=menuBox.value?.contains(document.activeElement)
  menu.value=false
  if(restore)void nextTick(()=>{if(p.visible)menuButton.value?.focus({preventScroll:true})})
}
function menuFocusOut(e:FocusEvent){
  if(e.relatedTarget instanceof Node&&!menuButton.value?.contains(e.relatedTarget)&&!menuBox.value?.contains(e.relatedTarget))menu.value=false
}
function escape(e:KeyboardEvent){
  if(!e.defaultPrevented&&e.key==='Escape'&&menu.value){dismissMenu();e.preventDefault();e.stopPropagation()}
}
const observer=new ResizeObserver(placeMenu)
watch(menu,open=>{if(open)void nextTick(placeMenu)})
onMounted(()=>{
  if(view.value)observer.observe(view.value)
  document.addEventListener('pointerdown',outside,true)
  window.addEventListener('keydown',escape,true)
  window.visualViewport?.addEventListener('resize',placeMenu)
})
onBeforeUnmount(()=>{
  observer.disconnect()
  document.removeEventListener('pointerdown',outside,true)
  window.removeEventListener('keydown',escape,true)
  window.visualViewport?.removeEventListener('resize',placeMenu)
})
// Resolve symbols only when the viewport moves, not on every CPU update.
const visibleSymbols=computed(()=>{
  const from=start.value,to=from+capacity.value*cols.value
  const result=new Map<number,(typeof spans.value)[number]>()
  for(const span of spans.value){
    const last=Math.min(to,span.end)
    for(let a=Math.max(from,span.from);a<last;a++)if(!result.has(a))result.set(a,span)
  }
  return result
})
// A row and its unchanged cells retain identity across incoming snapshots.
// Only the bounded visible rows become VNodes; the read window stays larger
// for smooth scrolling. Keep actual input elements for keyboard/IME editing.
const rows=computed<Map<number,MemoryCell[]>>(previous=>{
  if(!p.visible)return new Map()
  const result=new Map<number,MemoryCell[]>(),raw=page.value,marks=changed.value
  const pm=pointers.value,labels=visibleSymbols.value
  const width=cols.value,format=(upper.value?1:0)|(hexii.value?2:0)
  const selected=sel.value,edit=editing.value,typed=draft.value,limit=end.value,editable=canWrite.value
  for(let row=first.value;row<first.value+capacity.value;row++){
    const from=base.value+row*width
    if(from>=limit)break
    const old=previous?.get(row)
    let same=old?.length===width
    const cells=Array.from({length:width},(_,i)=>{
      const a=from+i,valid=a<limit,v=valid&&raw?raw.data[a-raw.at]:undefined
      const marker=pm.get(a),span=labels.get(a),label=span?.label,alternate=span?.alternate
      const chosen=selected===a,dim=grey.value&&v===0,changed=marks.has(a),editing=editable&&edit===a?typed:undefined
      const cell=old?.[i]
      if(cell&&cell.a===a&&cell.valid===valid&&cell.v===v&&cell.marker===marker&&cell.label===label&&
        cell.alternate===alternate&&cell.chosen===chosen&&cell.dim===dim&&cell.changed===changed&&
        cell.format===format&&cell.editing===editing)return cell
      same=false
      const addr=hex(a,5),sp=marker?.split(' · ').includes('SP')??false
      return {a,valid,v,marker,label,alternate,chosen,dim,changed,format,editing,sp,addr,
        title:[addr,marker,label].filter(Boolean).join(' · '),text:editing??(v===undefined?'':show(v)),
        character:v===undefined?' ':char(v)}
    })
    result.set(row,same?old!:cells)
  }
  return result
})
function codeAddress(){
  const a=sel.value
  if(name==='Flash'&&!p.caps.advanced)return a+0x80000
  if(name==='Rom'&&!p.caps.advanced&&a>=0x5e000&&a<0x60000)return a+0x12000
  return Math.floor(a/(p.caps.unit==='word'&&!mapped?2:1))
}
function monitor(write:boolean){
  const a=sel.value
  void act(async()=>{
    const points=await p.client.tool('points')
    if(!points.memory.some(b=>b[0]===a&&b[1]===write))await p.client.tool('break',a,write,false,true,false,false,0,255,0)
    menu.value=false;emit('go','points',a,'memory',write)
  })
}
</script>
<template>
<component :is="stack?'div':'section'" :id="stack?undefined:'panel-'+name" :role="stack?undefined:'tabpanel'" :aria-labelledby="stack?undefined:'tab-'+name" ref="view" class="tools mem-view">
  <div class="bar">
    <template v-if="!stack">
      <form @submit.prevent="act(async()=>move(address(input)))"><input v-model="input" :placeholder="hex(sel,5)" size="7" maxlength="8" :aria-label="t('AddressWindow.Address')"><button>↵</button></form>
    </template>
    <button @click="options=!options">{{t('HexEditor.Options')}}</button>
    <button ref="menuButton" aria-haspopup="true" :aria-expanded="menu" @pointerdown.prevent @click="toggleMenu">{{hex(sel,5)}} ⋯</button>
    <button v-if="!canWrite" @click="client.pause(true)">{{t('WatchWindow.Pause')}}</button>
    <small>{{pointers.get(sel)}} {{symbol(sel)?.label}}</small>
  </div>
  <div v-if="options" class="bar">
    <select v-model="cols"><option v-for="n in 29" :key="n" :value="n+3">{{t('HexEditor.ContextMenu.NCols').replace('%d',String(n+3))}}</option></select>
    <label><input type="checkbox" v-model="ascii">ASCII</label>
    <label><input type="checkbox" v-model="hexii">HexII</label>
    <label><input type="checkbox" v-model="grey">{{t('HexEditor.ContextMenu.GreyOutZeros')}}</label>
    <label><input type="checkbox" v-model="upper">{{t('HexEditor.ContextMenu.UppercaseHex')}}</label>
    <label><input type="checkbox" v-model="preview">{{t('HexEditor.ContextMenu.ShowDataPreview')}}</label>
  </div>
  <div v-if="menu" ref="menuBox" class="menu memory-menu" :style="menuStyle" @pointerdown.prevent @focusout="menuFocusOut" @cancel.prevent="dismissMenu" @click="menu=false">
    <template v-if="mapped">
      <button v-if="caps.bitmap" @click="emit('go','bitmap',sel)">{{t('Web.Bitmap')}} ↗</button>
      <button @click="monitor(false)">{{t('HexEditors.ContextMenu.MonitorRead')}}</button>
      <button @click="monitor(true)">{{t('HexEditors.ContextMenu.MonitorWrite')}}</button>
      <button v-if="caps.locks" @click="emit('go','locks',sel)">{{t('Web.Locks')}}</button>
    </template>
    <button @click="emit('go','code',codeAddress())">{{t('Web.Code')}} ↗</button>
    <button v-if="stack" @click="emit('go',name,sel)">{{name}} ↗</button>
  </div>
  <VirtualRows ref="grid" class="hex-view" v-model:first="first" :total="total"
    :editing-row="editing<0?undefined:Math.floor((editing-base)/cols)" @capacity="capacity=$event" @before-move="leave">
    <template #default="{row}">
      <MemoryRow v-if="rows.size" :cells="rows.get(row)??[]" :address="base+row*cols" :name="name" :ascii="ascii" :preserve-focus="editing>=0" :tab-entry="tabEntry"
        @context="contextMenu" @move="a=>move(a,true)"/>
    </template>
    <template #overlay>
      <!-- One real editor per visible memory view. Its address/position move,
           never its DOM identity, so arrows and full bytes do not close IME. -->
      <input v-if="p.visible" v-show="selectedCell" ref="editor" class="hex-cell memory-editor"
        :data-addr="selectedCell?.a" :style="editorStyle" :class="selectedCell&&memoryCellClasses(selectedCell)"
        :title="selectedCell?.title" :aria-label="name+' '+(selectedCell?.addr??'')+(selectedCell?.marker?' '+selectedCell.marker:'')"
        :maxlength="bits/4" :readonly="!canWrite" :disabled="selectedCell?.v===undefined&&editing<0"
        spellcheck="false" autocomplete="off" :value="selectedCell?.text??''"
        @focus="select" @click="selectText" @blur="finish(editing)" @input="edit" @keydown="key"
        @compositionstart="compositionStart" @compositionend="compositionEnd" @contextmenu.prevent="contextMenu(sel)">
    </template>
  </VirtualRows>
  <div v-if="preview" class="bar preview">
    <select v-model="type"><option v-for="v in types" :key="v">{{v}}</option></select>
    <select v-model="little"><option :value="true">LE</option><option :value="false">BE</option></select>
    <code>{{number}}</code>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
</component>
</template>
