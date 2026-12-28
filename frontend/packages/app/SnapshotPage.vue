<script setup lang="ts">
import {computed,ref,shallowRef,watch,watchEffect} from 'vue'
import {download,prepareDisplay} from '../renderer/capture'
import type {Model,Snapshot} from '../sdk'
import {type Panel,useStream} from './debug'
import {format,t,locale} from './i18n'

const p=defineProps<Panel & {model:Model,id:string}>()
const nodes=shallowRef<Snapshot[]>([])
const selected=ref(0),draft=ref(''),busy=ref(false),menu=ref<HTMLElement>()
const error=ref(''),collapsed=ref(new Set<number>())
const file=ref<HTMLInputElement>(),canvas=ref<HTMLCanvasElement>()
const current=computed(()=>nodes.value.find(n=>n[0]===selected.value))
const preview=shallowRef<Uint8Array>()
let draw:ReturnType<typeof prepareDisplay>|undefined
// A Save reply and the snapshot table are delivered separately. A queued old
// table must not discard the new selection before the row is published.
let pendingSaveSelection=0
const date=(time:number)=>new Date(time*1000).toLocaleString(locale.value.replace('_','-'))
useStream(p.client,'snapshots',2,()=>p.visible?[]:undefined,rows=>{
  nodes.value=rows
  if(pendingSaveSelection && rows.some(n=>n[0]===pendingSaveSelection))select(pendingSaveSelection)
  else if(!current.value)selected.value=0
},error)
const tree=computed(()=>{
  const children=new Map<number,Snapshot[]>()
  for(const n of nodes.value){
    if(!children.has(n[1]))children.set(n[1],[])
    children.get(n[1])!.push(n)
  }
  const result=[]
  const pending=(children.get(0)??[]).map(n=>({n,depth:0})).reverse()
  while(pending.length){
    const {n,depth}=pending.pop()!
    const group=children.get(n[0])
    result.push({n,depth,branch:!!group})
    if(group && !collapsed.value.has(n[0])){
      for(let i=group.length-1;i>=0;i--)pending.push({n:group[i],depth:depth+1})
    }
  }
  return result
})
watch(current,async(node,_,cleanup)=>{
  let cancelled=false
  cleanup(()=>cancelled=true)
  preview.value=undefined
  if(!node?.[6])return
  try{
    const bytes=await p.client.tool('snapshotPreview',node[0])
    if(!cancelled)preview.value=bytes
  }catch{if(!cancelled)error.value='Web.SnapshotFailed'}
})
watchEffect(cleanup=>{
  const c=canvas.value,b=preview.value
  if(!c || !b)return
  let cancelled=false
  cleanup(()=>cancelled=true)
  if(b[0]===76 && b[1]===67 && b[2]===68 && b[3]===1){
    const end=4+p.model.width*p.model.height
    draw??=prepareDisplay(p.model,p.id)
    draw.then(fn=>{
      if(!cancelled)fn(c,{pixels:b.subarray(4,end),icons:b.subarray(end)},2,'#d6e3d6')
    }).catch(()=>error.value='Web.CaptureFailed')
  }else{
    createImageBitmap(new Blob([b.slice()],{type:'image/bmp'})).then(img=>{
      if(!cancelled){
        c.width=img.width;c.height=img.height
        c.getContext('2d')!.drawImage(img,0,0)
      }
      img.close()
    }).catch(()=>{if(!cancelled)error.value='Web.CaptureFailed'})
  }
},{flush:'post'})
function select(id:number){
  pendingSaveSelection=0
  selected.value=id
  menu.value?.hidePopover?.()
}
function context(e:MouseEvent,id:number){
  select(id)
  const popup=menu.value
  if(!popup?.showPopover)return
  popup.showPopover()
  // Top-layer popovers keep the panel's zoom, mouse coordinates are viewport pixels.
  const bounds=popup.getBoundingClientRect()
  const scale=Number(getComputedStyle(popup.parentElement!).zoom)||1
  popup.style.left=Math.max(0,Math.min(e.clientX,innerWidth-bounds.width))/scale+'px'
  popup.style.top=Math.max(0,Math.min(e.clientY,innerHeight-bounds.height))/scale+'px'
}
watch(()=>p.visible,()=>menu.value?.hidePopover?.())
async function run(fn:()=>Promise<unknown>){
  if(busy.value)return
  menu.value?.hidePopover?.()
  error.value=''
  busy.value=true
  try{await fn()}catch{error.value='Web.SnapshotFailed'}
  finally{busy.value=false}
}
function save(){
  const parent=selected.value
  void run(async()=>{
    const id=await p.client.tool('snapshotSave',parent,draft.value.trim()||t('SnapshotWindow.SnapshotPrefix')+' '+(nodes.value.length+1))
    collapsed.value.delete(parent)
    draft.value=''
    if(nodes.value.some(n=>n[0]===id))select(id)
    else pendingSaveSelection=id
  })
}
function remove(){
  const node=current.value
  if(!node || !confirm(t('SnapshotWindow.DeleteWithChildren')+' · '+node[2]+'?'))return
  void run(async()=>{
    await p.client.tool('snapshotDelete',node[0])
    select(node[1])
  })
}
function exportFile(id:number,tree:boolean){
  void run(async()=>{
    const bytes=await p.client.exportSnapshots(id,tree)
    await download(new Blob([bytes]),p.model.name+'-'+(id||'all')+'.snapshot')
  })
}
function importFile(){
  const input=file.value!,source=input.files?.[0]
  input.value=''
  if(source)void run(async()=>{
    if(source.size>128*1024*1024)throw Error()
    await p.client.importSnapshots(new Uint8Array(await source.arrayBuffer()))
  })
}
</script>
<template>
<section class="tools" id="panel-snapshots" role="tabpanel" aria-labelledby="tab-snapshots">
  <form class="bar" @submit.prevent="save">
    <input v-model="draft" :placeholder="t('SnapshotWindow.Label')" maxlength="180" :disabled="busy">
    <button class="primary" :disabled="busy">{{t(selected?'SnapshotWindow.SaveChild':'SnapshotWindow.Save')}}</button>
    <button type="button" :disabled="busy" @click="file?.click()">{{t('SnapshotWindow.Import')}}</button>
    <button type="button" :disabled="busy||!nodes.length" @click="exportFile(0,true)">{{t('SnapshotWindow.ExportAll')}}</button>
    <input type="file" ref="file" accept=".snapshot" hidden @change="importFile">
  </form>
  <p v-if="error" role="alert">{{t(error==='Web.DebugFailed'?'Web.SnapshotFailed':error)}}</p>
  <div ref="menu" popover="auto" class="actions">
    <button :disabled="busy" @click="save">{{t('SnapshotWindow.SaveChild')}}</button>
    <button :disabled="busy" @click="run(()=>client.tool('snapshotLoad',selected))">{{t('SnapshotWindow.LoadThis')}}</button>
    <button class="delete" :disabled="busy" @click="remove">{{t('SnapshotWindow.DeleteWithChildren')}}</button>
  </div>
  <div class="split">
    <div class="tree">
      <button :aria-pressed="!selected" @click="select(0)">/ {{t('Web.Root')}}</button>
      <div class="row" v-for="{n,depth,branch} in tree" :key="n[0]" :style="{paddingLeft:Math.min(depth,15)*14+'px'}">
        <button class="fold" v-if="branch" :aria-expanded="!collapsed.has(n[0])" @click="collapsed.has(n[0])?collapsed.delete(n[0]):collapsed.add(n[0])">{{collapsed.has(n[0])?'▸':'▾'}}</button>
        <span class="fold" v-else>└</span>
        <button :aria-pressed="selected===n[0]" :title="date(n[3])" @click="select(n[0])" @contextmenu.stop.prevent="context($event,n[0])">
          {{n[2]||'#'+n[0]}}
        </button>
      </div>
    </div>
    <div v-if="current" class="detail">
      <div class="bar"><b>#{{current[0]}} · {{current[2]}}</b><time>{{date(current[3])}}</time></div>
      <canvas v-if="preview" ref="canvas"/>
      <small v-else-if="!current[6]">{{t('SnapshotWindow.NoPreview')}}</small>
      <div class="bar">
        <button class="primary" :disabled="busy" @click="run(()=>client.tool('snapshotLoad',selected))">{{t('SnapshotWindow.Load')}}</button>
        <button :disabled="busy" @click="exportFile(selected,false)">{{t('SnapshotWindow.ExportNode')}}</button>
        <button :disabled="busy" @click="exportFile(selected,true)">{{t('SnapshotWindow.ExportSubtree')}}</button>
        <button class="delete" :disabled="busy" @click="remove">{{t('SnapshotWindow.Delete')}}</button>
      </div>
      <small>{{format('SnapshotWindow.StateFmt',current[4],current[5])}}</small>
    </div>
  </div>
</section>
</template>
<style scoped>
.actions {inset:auto;margin:0;border:1px solid var(--line);border-radius:8px;padding:5px;box-shadow:0 5px 24px #183f3726;background:var(--surface)}
.tools .actions button {display:block;text-align:left;width:100%;background:var(--surface)}
.tools .actions .delete {color:var(--danger)}
.split {display:flex;gap:12px;flex-wrap:wrap}
.tree {flex:1 1 155px;max-height:52vh;overflow:auto;scrollbar-gutter:stable}
.detail {flex:2 1 280px;min-width:0}
.row {display:flex;align-items:center}
.tree button {background:none;text-align:left;overflow-wrap:anywhere;min-width:0;flex:1}
.tree button[aria-pressed=true] {background:var(--selected);color:var(--accent)}
.tree .fold {flex:0 0 23px;text-align:center;padding:4px}
canvas {max-width:100%;max-height:30vh;image-rendering:pixelated;margin-bottom:10px}
.tools button.delete {color:var(--danger);background:var(--danger-bg)}
time,small {color:var(--muted)}
</style>
