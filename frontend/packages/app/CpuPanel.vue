<script setup lang="ts">
import DebugWindowBar from './DebugWindowBar.vue'
import { activeOpacity, idleOpacity, debugFontSize, debugBarScale } from './preferences'
import {singleWindowHost} from '../sdk/transport'
import { defineAsyncComponent, nextTick, computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import type { Client, LiveData, CpuState, DebugCommand, Frame, Model, Register } from '../sdk'
import {useDock,position,stripHeight} from './docking'
import { pluginText,t } from './i18n'
import type { Capabilities,SymbolRow } from '../sdk'
import { registerHex,useStream,useHighlights,type Jump,type PanelFrame } from './debug'
import type {PluginTab} from '../sdk'
import HardwarePage from './HardwarePage.vue'
import SnapshotPage from './SnapshotPage.vue'
import QrPage from './QrPage.vue'
import VariablesPage from './VariablesPage.vue'
import BitmapPage from './BitmapPage.vue'
import CallsPage from './CallsPage.vue'
import FilesPage from './FilesPage.vue'
import CodePage from './CodePage.vue'
import MemoryPage from './MemoryPage.vue'
import PointsPage from './PointsPage.vue'
import SymbolPage from './SymbolPage.vue'
import WatchExtra from './WatchExtra.vue'
import RopPage from './RopPage.vue'
import RopCompilerPage from './RopCompilerPage.vue'


const PluginPage=import.meta.env.MODE==='wasm'||import.meta.env.MODE==='debugger'
  ?null:defineAsyncComponent(()=>import('./PluginPage.vue'))
const props = defineProps<{client:Client, frame:Frame, model:Model, id:string, standalone:boolean, folded:boolean}>()
defineEmits<{pause:[],reset:[],separate:[]}>()
const cpu = shallowRef<CpuState>()
const editing = ref(''), draft = ref(''), error = ref('')
const stepping = ref(false)
const changed = useHighlights<string>(()=>!!cpu.value?.paused,500)
const caps=shallowRef<Capabilities>()
const symbols=shallowRef<SymbolRow[]>([])
const jump=ref<Jump>()
// Follow CreateDebuggerGuiWindows and GetEditors, then append the web-only tab.
const plugins=shallowRef<Record<string,PluginTab>>({})
const tabs=computed(()=>{
  const c=caps.value
  const order=['files','variables','hardware','labels','watch','calls','code','rop','points','locks','ropCompiler','snapshots','qr','bitmap'] as const
  const pages=order.filter(key=>key==='watch'||key==='code'||key==='points'||c?.[key])
  const spaces=c?.spaces.map(s=>s[0])??[]
  // ePS places Flash after Rom. The nX aggregate address space comes last.
  if(spaces.includes('Regs') && spaces.includes('Flash'))spaces.splice(1,0,...spaces.splice(spaces.indexOf('Flash'),1))
  return [...pages,...spaces.filter(name=>name!=='All'),...spaces.filter(name=>name==='All'),'instance',...Object.keys(plugins.value)]
})
const tabLabels:Record<string,string> = {hardware:'Web.Hardware',snapshots:'SnapshotWindow.Title',qr:'Web.Qr',
  variables:'Web.Variables',bitmap:'Web.Bitmap',calls:'Web.Calls',files:'Web.Files',
  watch:'Web.Watch',code:'Web.Code',rop:'Web.Rop',ropCompiler:'Web.RopCompiler',points:'Web.Points',labels:'Web.Labels',locks:'Web.Locks',instance:'Web.Instance'}
function label(tab:string){
  const plugin=plugins.value[tab]
  if(plugin)return pluginText(plugin,plugin.title)
  return tabLabels[tab]?t(tabLabels[tab]):tab
}
const {floats,floatIndex,closeWindow,dragFloat,folded:windowFolded,toggleFold,layer,windowActive,host,layout,visible,active,opened,compact,switchTab,focus,command,resize,
  dragged,preview,start,over,finishDrop,clearDrag,canSplit}=useDock(tabs,()=>!!caps.value,props.standalone)
const shown=(tab:string)=>visible.value.has(tab) && (floatIndex(tab)>=0?!windowFolded(tab):!props.folded)
function slotStyle(tab:string){
  const rect=visible.value.get(tab)
  if(!rect)return
  if(floatIndex(tab)<0)return position(rect)
  return {...position(rect,windowFolded(tab)?Math.round(40*debugBarScale.value)+2:0),
    zIndex:layer(tab),opacity:(windowActive(tab)?activeOpacity.value:idleOpacity.value)/100,'--debug-scale':debugFontSize.value/13}
}
const sides=['left','right','top','bottom'] as const
// Non-display debugger tabs only need execution state. Keep their frame prop
// stable when an LCD pixel/indicator alone changes, even for retained tabs.
const frameState=computed<PanelFrame>(previous=>{
  const {paused,resetId,revision}=props.frame
  return previous&&previous.paused===paused&&previous.resetId===resetId&&previous.revision===revision
    ?previous:{paused,resetId,revision}
})
const panel=(tab:string)=>({client:props.client,frame:frameState.value,caps:caps.value!,symbols:symbols.value,
  visible:shown(tab),focused:shown(tab) && active.value===tab})
const spaceMap=computed(()=>new Map(caps.value?.spaces.map(s=>[s[0],s])))
function go(space:string,address:number,kind?:string,write?:boolean) {
  if (space==='data') {
    const list=caps.value?.spaces.filter(s=>s[4] && address>=s[1] && address<s[1]+s[2])
    space=list?.sort((a,b)=>a[2]-b[2])[0]?.[0]??'All'
  }
  if (!tabs.value.includes(space)) {error.value='Web.Invalid';return}
  switchTab(space)
  jump.value={space,address,kind,write}
}
function navigateTabs(event:KeyboardEvent,list:string[],tab:string) {
  const i=list.indexOf(tab)
  const index={ArrowLeft:(i+list.length-1)%list.length,ArrowRight:(i+1)%list.length,Home:0,End:list.length-1}[event.key]
  if (index===undefined) return
  event.preventDefault()
  switchTab(list[index])
  document.getElementById('tab-'+list[index])?.focus()
}
async function init(){
  try {
    const [capabilities,extra]=await Promise.all([props.client.tool('caps'),PluginPage?props.client.tool('plugins'):[]])
    plugins.value=Object.fromEntries(extra.map(item=>['plugin-'+item.id,item]))
    caps.value=capabilities
    await nextTick()
    document.getElementById('tab-'+active.value)?.scrollIntoView({block:'nearest',inline:'nearest'})
    if (caps.value.labels) symbols.value=await props.client.tool('labels')
  } catch {error.value='Web.DebugFailed'}
}
const paused = computed(()=>props.frame.paused && cpu.value?.paused)
const groups = computed(()=>{
  const groups = new Map<string,Register[]>()
  for (const reg of cpu.value?.registers ?? []) {
    const key = reg[0].match(/^(CR|ER|R|E(?:LR|CSR|PSW))\d+$/)?.[1] ?? 'CPU'
    const section = key.startsWith('E') ? 'EX' : key
    if (!groups.has(section)) groups.set(section,[])
    groups.get(section)!.push(reg)
  }
  return groups
})
let disposed=false
function apply(result:CpuState,command=false){
  const prev=cpu.value
  cpu.value=result
  if(!prev)return
  const now=performance.now()
  const updates=result.registers.filter(([,value],i)=>prev.registers[i]?.[1]!==value)
  if(!result.paused||!prev.paused||command||updates.length){
    const marks=new Map(result.paused?undefined:changed.value)
    for(const [name] of updates)marks.set(name,now)
    changed.value=marks
  }
}
const execution=shallowRef<LiveData['position']>()
const positionTabs=['code','Rom','Flash']
const showPosition=computed(()=>positionTabs.some(shown))
useStream(props.client,'position',()=>positionTabs.includes(active.value)?60:30,()=>showPosition.value?[]:undefined,
  value=>execution.value=value,error)
const watching=computed(()=>shown('watch'))
useStream(props.client,'cpu',()=>active.value==='watch'?60:30,()=>watching.value?[]:undefined,
  state=>apply({...state,error:''}),error)
async function request(...command:DebugCommand){
  if(command[0]==='step')stepping.value=true
  try{
    const result=await props.client.debug(...command)
    if(disposed)return
    apply(result,true)
    error.value=result.error==='idle'?'Web.Idle':result.error==='running'?'Web.PauseFirst':
      result.error?'Web.InvalidRegister':''
  }catch{error.value='Web.DebugFailed'}
  finally{
    if(command[0]==='step')stepping.value=false
  }
}
onMounted(init)
onBeforeUnmount(()=>disposed=true)
function cancel() {
  editing.value=''
  error.value=''
}
watch(()=>props.model,init)
watch([()=>props.frame.paused,()=>props.frame.resetId],([pause,reset],[oldPause,oldReset])=>{
  if (pause!==oldPause || reset!==oldReset) cancel()
})
let original = 0
function edit(event:FocusEvent, [name,value,mask]:Register) {
  const field=event.target as HTMLInputElement
  if (!paused.value || !mask) return
  error.value=''
  editing.value=name
  original=value
  draft.value=registerHex(name,value,caps.value,mask)
  field.select()
}
function finish(event:Event, [name,current,mask]:Register) {
  if (editing.value!==name) return
  const field=event.target as HTMLInputElement
  const value=Number.parseInt(draft.value,16)
  if (!/^[0-9a-f]{1,6}$/i.test(draft.value) || (value & ~mask)) {
    error.value='Web.InvalidRegister'
    if (event.type==='keydown') { field.select(); return }
  } else if (paused.value && value!==original && value!==current) {
    error.value=''
    void request('write',name,value)
  }
  editing.value=''
  field.blur()
}
</script>

<template>
  <div ref="host" class="dock-host" :style="{'--debug-scale':debugFontSize/13}" @dragover="over" @drop.capture="finishDrop" @dragend="clearDrag"
    @dragleave="!($event.currentTarget as HTMLElement).contains($event.relatedTarget as Node) && (preview=undefined)">
    <div v-for="(pane,index) in layout.panes" :key="index" class="tab-strip" :style="position(pane,stripHeight)"
      :class="{current:layout.panes.length>1 && active===pane.group.active}">
      <div class="debug-tabs" role="tablist" :aria-label="t('Web.Debugger')" @keydown="navigateTabs($event,pane.group.tabs,pane.group.active)">
        <button v-for="tab in pane.group.tabs" :key="tab" role="tab" :id="'tab-'+tab" :aria-controls="'panel-'+tab"
          :aria-selected="pane.group.active===tab" :tabindex="pane.group.active===tab ? 0 : -1"
          :draggable="!compact" @dragstart="start($event,tab)" @click="switchTab(tab)">{{ label(tab) }}</button>
      </div>
      <label class="tab-picker">▾<select :aria-label="t('Web.Debugger')" :value="pane.group.active" @change="switchTab(($event.target as HTMLSelectElement).value)">
        <option v-for="tab in pane.group.tabs" :key="tab" :value="tab">{{ label(tab) }}</option>
      </select></label>
      <label class="tab-picker dock-picker" :title="t('Web.Layout')">
        <svg width="16" height="16" viewBox="0 0 16 16" stroke="currentColor" fill="none" aria-hidden="true"><rect x="1" y="2" width="14" height="12" rx="1"/><path d="M8 2v12M8 8h7"/></svg>
        <select :aria-label="t('Web.Layout')" @change="command(pane.group,$event)">
          <option disabled value="" selected>{{t('Web.Layout')}}</option>
          <option v-for="side in sides" :key="side" :value="side" :disabled="compact||pane.group.tabs.length<2||!canSplit(pane,side)">{{t('Web.Split.'+side)}}</option>
          <option value="float" :disabled="floats.length>=tabs.length-1">{{t('Web.Separate')}}</option>
          <option value="merge" :disabled="!compact&&!layout.bars.length&&!floats.length">{{t('Web.Merge')}}</option>
          <option value="reset">{{t('Web.DefaultLayout')}}</option>
        </select>
      </label>
    </div>
    <div v-for="(bar,i) in layout.bars" :key="'bar'+i" role="separator" class="dock-divider" :class="bar.branch.axis"
      :aria-label="t('Web.Resize')" :aria-orientation="bar.branch.axis==='x'?'vertical':'horizontal'"
      :style="position(bar)" @pointerdown.prevent="resize($event,bar)"></div>
    <div v-if="dragged && preview" class="dock-preview" :style="position(preview)"></div>
    <!-- Keep the same tab component when moving it outside the main window’s stacking context. -->
    <Teleport v-for="tab in opened" :key="tab" to=".workspace" :disabled="floatIndex(tab)<0">
    <div v-show="visible.has(tab)" class="dock-slot" @contextmenu.stop
      :class="{'float-slot':floatIndex(tab)>=0,'float-active':floatIndex(tab)>=0&&windowActive(tab),'window-folded':windowFolded(tab)}"
      :data-debug-window="floatIndex(tab)>=0?tab:undefined"
      :style="slotStyle(tab)" @pointerdown.capture="focus(tab)" @focusin="focus(tab)">
      <DebugWindowBar v-if="floatIndex(tab)>=0" class="float-bar" :style="{zoom:debugBarScale}"
        :label-id="'tab-'+tab" :title="label(tab)" :folded="windowFolded(tab)" foldable
        @close="closeWindow(tab)" @fold="toggleFold(tab)" @move="dragFloat($event,tab)"/>
      <template v-if="caps">
        <PluginPage v-if="PluginPage && plugins[tab]" :plugin="plugins[tab]" :client="client" :visible="shown(tab)"/>
        <HardwarePage v-if="tab==='hardware'" v-bind="{...panel('hardware'),frame}" :model="model" :id="id"/>
        <SnapshotPage v-if="tab==='snapshots'" v-bind="panel('snapshots')" :model="model" :id="id"/>
        <QrPage v-if="tab==='qr'" v-bind="panel('qr')"/>
        <VariablesPage v-if="tab==='variables'" v-bind="panel('variables')" @go="go"/>
        <BitmapPage v-if="tab==='bitmap'" v-bind="panel('bitmap')" :jump="jump"/>
        <CallsPage v-if="tab==='calls'" v-bind="panel('calls')" @go="go"/>
        <FilesPage v-if="tab==='files'" v-bind="panel('files')" @go="go"/>
        <CodePage v-if="tab==='code'" v-bind="panel('code')" :pc="execution?.pc" :jump="jump" @go="go" @pause="$emit('pause')"/>
        <RopPage v-if="tab==='rop'" v-bind="panel('rop')"/>
        <PointsPage v-if="tab==='points'" v-bind="panel('points')" :jump="jump" @go="go"/>
        <RopCompilerPage v-if="tab==='ropCompiler'" v-bind="panel('ropCompiler')"/>
        <MemoryPage v-if="spaceMap.has(tab)" v-bind="panel(tab)" :execution="tab==='Rom'||tab==='Flash'?execution:undefined" :space="spaceMap.get(tab)!" :jump="jump" @go="go"/>
        <SymbolPage v-if="tab==='labels'||tab==='locks'" v-bind="panel(tab)" :tab="tab" :jump="jump" @go="go"/>
      </template>
      <section v-if="tab==='watch'" role="tabpanel" id="panel-watch" aria-labelledby="tab-watch">
        <div class="cpu-controls">
          <button :disabled="stepping" @click="$emit('pause')">{{ t(frame.paused?'WatchWindow.Continue':'WatchWindow.Pause') }}</button>
          <button :disabled="!paused || stepping" @click="request('step')">{{ t('CodeViewer.Step') }}</button>
          <button :disabled="stepping" @click="$emit('reset')">{{ t('Web.Reset') }}</button>
        </div>
        <div v-for="[group,regs] in groups" :key="group" class="reg-grid">
          <label v-for="reg in regs" :key="reg[0]" :class="{changed:changed.has(reg[0])}">
            <span>{{ reg[0] }}</span>
            <input :value="editing===reg[0] ? draft : registerHex(reg[0],reg[1],caps,reg[2])" :aria-label="reg[0]+' (HEX)'"
              :disabled="!paused || !reg[2]" autocomplete="off" spellcheck="false"
              @focus="edit($event,reg)" @input="draft=($event.target as HTMLInputElement).value"
              @keydown.enter.prevent="finish($event,reg)" @blur="finish($event,reg)"
              @keydown.esc.prevent="cancel(); ($event.target as HTMLInputElement).blur()">
          </label>
        </div>
        <WatchExtra v-if="caps" v-bind="panel('watch')" @go="go"/>
        <p v-if="error" role="alert">{{ t(error) }}</p>
      </section>
      <section v-if="tab==='instance'" role="tabpanel" id="panel-instance" aria-labelledby="tab-instance">
        <div class="cpu-head">
          <h2>{{ model.name }} <small>{{ cpu?.architecture }}</small></h2>
          <span :class="{paused:frame.paused}">{{ t(frame.paused?'StatusBar.Paused':'StatusBar.Running') }}</span>
        </div>
        <dl>
          <dt>{{ t('Web.Instance') }}</dt><dd>#{{ id.slice(-6) }}</dd>
          <dt>LCD</dt><dd>{{ model.width }} × {{ model.height }}</dd>
          <dt>{{ t('Web.Frame') }}</dt><dd>{{ frame.seq }}</dd>
          <dt>{{ t('Web.Held') }}</dt><dd>{{ frame.held.join(', ') || '—' }}</dd>
        </dl>
        <div class="tools instance-settings">
          <div v-if="!standalone || floats.length" class="panel-opacity">
            <label class="setting-row">{{ t('Web.OpacityActive') }}<input type="range" min="10" max="100" v-model.number="activeOpacity"><output>{{activeOpacity}}%</output></label>
            <label class="setting-row">{{ t('Web.OpacityIdle') }}<input type="range" min="10" max="100" v-model.number="idleOpacity"><output>{{idleOpacity}}%</output></label>
          </div>
          <div class="setting-row panel-font">
            <div class="font-caption">
              <label for="debug-font-size">{{t('Web.DebugFontSize')}}</label>
              <button class="reset-font" :disabled="debugFontSize===13" @click="debugFontSize=13"
                :aria-label="t('Web.DebugFontSize')+' · '+t('Web.Reset')+' (13 px)'" :title="t('Web.Reset')+' (13 px)'">
                <svg width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
                  <path d="M3 4v6h6M3.5 10a9 9 0 1 1 1 7"/>
                </svg>
              </button>
            </div>
            <select id="debug-font-size" v-model.number="debugFontSize">
              <option v-for="size in 15" :key="size" :value="size+6">{{size+6}} px</option>
            </select>
          </div>
        </div>
        <button v-if="!standalone && !singleWindowHost()" @click="$emit('separate')">{{ t('Web.DebugWindow') }}</button>
      </section>
      <div v-if="floatIndex(tab)>=0 && !windowFolded(tab)" class="grip" :title="t('Web.Resize')" @pointerdown.prevent="dragFloat($event,tab,true)"></div>
    </div>
    </Teleport>
  </div>
</template>

<style scoped>
.dock-host {position:relative;flex:1;min-height:0;overflow:hidden;isolation:isolate}
.tab-strip,.dock-slot,.dock-divider,.dock-preview {position:absolute;box-sizing:border-box}
.tab-strip {align-items:stretch;z-index:1}
.tab-strip.current {background:var(--hover)}
.tab-strip {font-size:calc(14px * var(--debug-scale))}
.tab-strip .debug-tabs {min-width:0;overflow-y:hidden;gap:1em;padding:0 .85em}
.debug-tabs button {padding:0 .15em;line-height:1.2;user-select:none}
.tab-strip .tab-picker {flex-basis:max(24px,2.3em);padding:0;display:flex;align-items:center}
.tab-picker svg {width:1.15em;height:1.15em}
.tab-picker select {height:100%;font:inherit}
.dock-slot > :deep([role=tabpanel]) {zoom:var(--debug-scale)}
.instance-settings {container-type:inline-size;display:grid;gap:10px;border-top:1px solid var(--line);padding-top:14px;margin-bottom:14px}
.panel-opacity {display:contents}
.instance-settings .setting-row {display:grid;align-items:center;grid-template-columns:minmax(0,1fr) minmax(90px,1.15fr) 64px;gap:10px;min-height:26px}
.instance-settings .setting-row input {width:100%;min-width:0;max-width:none;margin:0;accent-color:var(--accent)}
.setting-row output {text-align:right;font-variant-numeric:tabular-nums;white-space:nowrap}
.instance-settings .setting-row.panel-font {grid-template-columns:minmax(0,1fr) auto}
.panel-font select {min-width:5.5em;min-height:32px;font-variant-numeric:tabular-nums}
.font-caption {display:flex;align-items:center;gap:4px}
.font-caption .reset-font {display:grid;place-items:center;padding:4px;background:transparent;color:var(--accent)}
.font-caption .reset-font:disabled {cursor:default;color:var(--muted)}
.font-caption .reset-font:enabled:hover {background:var(--hover)}
@container (max-width:440px) {
  .instance-settings .setting-row {grid-template-columns:minmax(0,1fr) auto;row-gap:2px}
  .setting-row output {grid-column:2;grid-row:1}
  .setting-row input {grid-column:1/-1;grid-row:2}
}

.debug .dock-picker {padding:0;color:var(--secondary)}
.tab-picker:hover,.tab-picker:focus-within {background:var(--selected)}
.dock-slot {display:flex;flex-direction:column;padding-top:v-bind("stripHeight+'px'");overflow:hidden}
.dock-slot.float-slot {position:fixed;padding:0;background:var(--field);border:1px solid var(--line);border-radius:6px;box-shadow:0 4px 18px #0004}
.float-slot.float-active {border-color:var(--primary)}
.float-slot {overflow-wrap:anywhere}
.float-slot.window-folded > :deep([role=tabpanel]) {display:none}
.dock-divider {background:var(--line);touch-action:none;z-index:2}
.dock-divider.x {cursor:col-resize}
.dock-divider.y {cursor:row-resize}
.dock-divider::after {content:"";position:absolute;background:var(--rail);border-radius:2px}
.dock-divider.x::after {inset:calc(50% - 16px) 2px}
.dock-divider.y::after {inset:2px calc(50% - 16px)}
.dock-divider:is(:hover,:active)::after {background:var(--primary)}
.dock-preview {pointer-events:none;z-index:4;box-shadow:inset 0 0 0 2px var(--accent);background:#239c852b}
</style>
