<script setup lang="ts">
import { nextTick, computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import type { Client, CpuState, DebugCommand, Frame, Model, Register } from '../sdk'
import { t } from './i18n'
import type { Capabilities,SymbolRow } from '../sdk'
import { useStream,useHighlights,type Jump } from './debug'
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


const props = defineProps<{client:Client, frame:Frame, model:Model, id:string, standalone:boolean}>()
defineEmits<{pause:[],reset:[],separate:[]}>()
const cpu = shallowRef<CpuState>()
const editing = ref(''), draft = ref(''), error = ref('')
const stepping = ref(false)
const changed = useHighlights<string>(()=>!!cpu.value?.paused,500)
const caps=shallowRef<Capabilities>()
const symbols=shallowRef<SymbolRow[]>([])
const active=ref('watch')
const jump=ref<Jump>()
// Follow CreateDebuggerGuiWindows and GetEditors, then append the web-only tab.
const tabs=computed(()=>{
  const c=caps.value
  const order=['files','variables','hardware','labels','watch','calls','code','rop','points','locks','ropCompiler','snapshots','qr','bitmap'] as const
  const pages=order.filter(key=>key==='watch'||key==='code'||key==='points'||c?.[key])
  const spaces=c?.spaces.map(s=>s[0])??[]
  // ePS places Flash after Rom. The nX aggregate address space comes last.
  if(spaces.includes('Regs') && spaces.includes('Flash'))spaces.splice(1,0,...spaces.splice(spaces.indexOf('Flash'),1))
  return [...pages,...spaces.filter(name=>name!=='All'),...spaces.filter(name=>name==='All'),'instance']
})
const tabLabels:Record<string,string> = {hardware:'Web.Hardware',snapshots:'SnapshotWindow.Title',qr:'Web.Qr',
  variables:'Web.Variables',bitmap:'Web.Bitmap',calls:'Web.Calls',files:'Web.Files',
  watch:'Web.Watch',code:'Web.Code',rop:'Web.Rop',ropCompiler:'Web.RopCompiler',points:'Web.Points',labels:'Web.Labels',locks:'Web.Locks',instance:'Web.Instance'}
const label=(tab:string)=>tabLabels[tab]?t(tabLabels[tab]):tab
const panel=(tab:string)=>({client:props.client,frame:props.frame,caps:caps.value!,symbols:symbols.value,visible:active.value===tab})
const opened=ref(new Set<string>())
function switchTab(tab:string) {
  active.value=tab
  opened.value.add(tab)
  void nextTick(()=>document.getElementById('tab-'+tab)?.scrollIntoView({block:'nearest',inline:'nearest'}))
}
function go(space:string,address:number,kind?:string,write?:boolean) {
  if (space==='data') {
    const list=caps.value?.spaces.filter(s=>s[4] && address>=s[1] && address<s[1]+s[2])
    space=list?.sort((a,b)=>a[2]-b[2])[0]?.[0]??'All'
  }
  if (!tabs.value.includes(space)) {error.value='Web.Invalid';return}
  switchTab(space)
  jump.value={space,address,kind,write}
}
function navigateTabs(event:KeyboardEvent) {
  const list=tabs.value, i=list.indexOf(active.value)
  const index={ArrowLeft:(i+list.length-1)%list.length,ArrowRight:(i+1)%list.length,Home:0,End:list.length-1}[event.key]
  if (index===undefined) return
  event.preventDefault()
  switchTab(list[index])
  document.getElementById('tab-'+list[index])?.focus()
}
async function init(){
  try {
    caps.value=await props.client.tool('caps')
    await nextTick()
    document.getElementById('tab-'+active.value)?.scrollIntoView({block:'nearest',inline:'nearest'})
    if (caps.value.labels) symbols.value=await props.client.tool('labels')
  } catch {error.value='Web.DebugFailed'}
}
const paused = computed(()=>props.frame.paused && cpu.value?.paused)
const hex = (n:number,mask:number)=>n.toString(16).toUpperCase().padStart(Math.max(2,mask.toString(16).length),'0')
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
useStream(props.client,'cpu',30,()=>active.value==='watch'?[]:undefined,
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
  draft.value=hex(value,mask)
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
  <div class="tab-strip">
  <div class="debug-tabs" role="tablist" :aria-label="t('Web.Debugger')" @keydown="navigateTabs">
    <button v-for="tab in tabs" :key="tab" role="tab" :id="'tab-'+tab" :aria-controls="'panel-'+tab"
      :aria-selected="active===tab" :tabindex="active===tab ? 0 : -1"
      @click="switchTab(tab)">{{ label(tab) }}</button>
  </div>
  <label class="tab-picker">▾<select :aria-label="t('Web.Debugger')" :value="active" @change="switchTab(($event.target as HTMLSelectElement).value)">
    <option v-for="tab in tabs" :key="tab" :value="tab">{{ label(tab) }}</option>
  </select></label>
  </div>
  <template v-if="caps">
    <HardwarePage v-if="opened.has('hardware')" v-show="active==='hardware'" v-bind="panel('hardware')" :model="model" :id="id"/>
    <SnapshotPage v-if="opened.has('snapshots')" v-show="active==='snapshots'" v-bind="panel('snapshots')" :model="model" :id="id"/>
    <QrPage v-if="opened.has('qr')" v-show="active==='qr'" v-bind="panel('qr')"/>
    <VariablesPage v-if="opened.has('variables')" v-show="active==='variables'" v-bind="panel('variables')" @go="go"/>
    <BitmapPage v-if="opened.has('bitmap')" v-show="active==='bitmap'" v-bind="panel('bitmap')" :jump="jump"/>
    <CallsPage v-if="opened.has('calls')" v-show="active==='calls'" v-bind="panel('calls')" @go="go"/>
    <FilesPage v-if="opened.has('files')" v-show="active==='files'" v-bind="panel('files')" @go="go"/>
    <CodePage v-if="opened.has('code')" v-show="active==='code'" v-bind="panel('code')" :jump="jump" @go="go" @pause="$emit('pause')"/>
    <RopPage v-if="opened.has('rop')" v-show="active==='rop'" v-bind="panel('rop')"/>
    <PointsPage v-if="opened.has('points')" v-show="active==='points'" v-bind="panel('points')" :jump="jump" @go="go"/>
    <RopCompilerPage v-if="opened.has('ropCompiler')" v-show="active==='ropCompiler'" v-bind="panel('ropCompiler')"/>
    <template v-for="space in caps.spaces" :key="space[0]">
      <MemoryPage v-if="opened.has(space[0])" v-show="active===space[0]" v-bind="panel(space[0])" :space="space" :jump="jump" @go="go"/>
    </template>
    <template v-for="tab in ['labels','locks']" :key="tab">
      <SymbolPage v-if="opened.has(tab)" v-show="active===tab" v-bind="panel(tab)" :tab="tab" :jump="jump" @go="go"/>
    </template>
  </template>
  <section v-show="active==='watch'" role="tabpanel" id="panel-watch" aria-labelledby="tab-watch">
    <div class="cpu-controls">
      <button :disabled="stepping" @click="$emit('pause')">{{ t(frame.paused?'WatchWindow.Continue':'WatchWindow.Pause') }}</button>
      <button :disabled="!paused || stepping" @click="request('step')">{{ t('CodeViewer.Step') }}</button>
      <button :disabled="stepping" @click="$emit('reset')">{{ t('Web.Reset') }}</button>
    </div>
    <div v-for="[group,regs] in groups" :key="group" class="reg-grid">
      <label v-for="reg in regs" :key="reg[0]" :class="{changed:changed.has(reg[0])}">
        <span>{{ reg[0] }}</span>
        <input :value="editing===reg[0] ? draft : hex(reg[1],reg[2])" :aria-label="reg[0]+' (HEX)'"
          :disabled="!paused || !reg[2]" autocomplete="off" spellcheck="false"
          @focus="edit($event,reg)" @input="draft=($event.target as HTMLInputElement).value"
          @keydown.enter.prevent="finish($event,reg)" @blur="finish($event,reg)"
          @keydown.esc.prevent="cancel(); ($event.target as HTMLInputElement).blur()">
      </label>
    </div>
    <WatchExtra v-if="caps" v-bind="panel('watch')" @go="go"/>
    <p v-if="error" role="alert">{{ t(error) }}</p>
  </section>
  <section v-show="active==='instance'" role="tabpanel" id="panel-instance" aria-labelledby="tab-instance">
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
    <button v-if="!standalone" @click="$emit('separate')">{{ t('Web.Separate') }}</button>
  </section>
</template>
