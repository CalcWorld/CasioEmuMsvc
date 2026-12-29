<script setup lang="ts">
import {computed,onBeforeUnmount,onMounted,reactive,ref,shallowRef,watch} from 'vue'
import type {Panel} from './debug'
import type {RopCompilerData} from '../sdk'
import {useActions,useStream} from './debug'
import {format,t} from './i18n'

const p=defineProps<Panel>()
const defaultSource='home:\n    hex 30 30 30 30\nmsg:\n    str "HELLO"\n    0x1234\n'
const state=shallowRef<RopCompilerData>()
const source=ref(defaultSource)
const database=ref('')
const sourceDirty=ref(false),databaseDirty=ref(false)
const baseText=ref('08154'),baseDirty=ref(false)
const pending=ref(false)
let fileRead=0
const outputView=ref<'editor'|'hex'|'raw'>('editor')
const hexOptionsVisible=ref(false)
const hexOptions=reactive({ascii:true,dataPreview:true,uppercase:true,columns:16})
const cursorLine=ref(1),cursorColumn=ref(1)
const selectedCell=ref<number|null>(null)
const sourceEditor=ref<HTMLTextAreaElement>(),highlightLayer=ref<HTMLPreElement>(),databaseFile=ref<HTMLInputElement>()
const {act,error}=useActions()
useStream(p.client,'ropCompiler',1,()=>p.visible?[]:undefined,value=>{
  state.value=value
  if(!sourceDirty.value)source.value=value.source??defaultSource
  if(!baseDirty.value)baseText.value=value.base.toString(16).toUpperCase().padStart(5,'0')
},error)
const output=computed(()=>state.value?.bytes?Array.from(state.value.bytes,b=>b.toString(16).padStart(2,'0').toUpperCase()).join(' '):'')
const rawOutput=computed(()=>state.value?.bytes?Array.from(state.value.bytes,(b,i)=>`result[${i.toString().padStart(4,'0')}] = 0x${b.toString(16).padStart(2,'0').toUpperCase()}`).join('\n'):'')
// Only create cells for the editor viewport. Native scrolling keeps its
// position across tab switches and changes of the debugger font size.
const hexEditor=ref<HTMLElement>()
const rowHeight=21
const first=ref(0),capacity=ref(20)
const rowCount=computed(()=>Math.ceil((state.value?.bytes.length??0)/hexOptions.columns))
function scrollHex(){
  const el=hexEditor.value
  if(!el?.clientHeight)return
  first.value=Math.max(0,Math.floor(el.scrollTop/rowHeight)-5)
  capacity.value=Math.ceil(el.clientHeight/rowHeight)+10
}
watch(hexEditor,(el,_,cleanup)=>{
  if(!el)return
  const observer=new ResizeObserver(scrollHex)
  observer.observe(el)
  cleanup(()=>observer.disconnect())
})
const startRow=computed(()=>Math.min(first.value,Math.max(0,rowCount.value-capacity.value)))
const hexRows=computed(()=>{
  const bytes=state.value?.bytes??new Uint8Array()
  const rows:{address:number,cells:(number|undefined)[],ascii:string}[]=[]
  if(!p.visible||outputView.value!=='editor')return rows
  const end=Math.min(bytes.length,(startRow.value+capacity.value)*hexOptions.columns)
  for(let offset=startRow.value*hexOptions.columns;offset<end;offset+=hexOptions.columns){
    const cells=Array.from({length:hexOptions.columns},(_,i)=>bytes[offset+i])
    rows.push({address:state.value!.base+offset,cells,ascii:cells.filter((v):v is number=>v!==undefined).map(v=>v>=32&&v<127?String.fromCharCode(v):'.').join('')})
  }
  return rows
})
const dataPreview=computed(()=>{
  const bytes=state.value?.bytes??new Uint8Array()
  const selected=selectedCell.value
  if(selected===null || selected<state.value!.base || selected>=state.value!.base+bytes.length)return ''
  const offset=selected-state.value!.base
  const u8=offset<bytes.length?String(bytes[offset]):'—'
  const u16le=offset+1<bytes.length?String(bytes[offset]|(bytes[offset+1]<<8)):'—'
  const u16be=offset+1<bytes.length?String((bytes[offset]<<8)|bytes[offset+1]):'—'
  const u32le=offset+3<bytes.length?String(((bytes[offset]|(bytes[offset+1]<<8)|(bytes[offset+2]<<16)|(bytes[offset+3]<<24))>>>0)):'—'
  return `0x${selected.toString(16).toUpperCase().padStart(5,'0')} · U8 ${u8} · U16 LE ${u16le} · U16 BE ${u16be} · U32 LE ${u32le}`
})
function formatByte(value:number){
  const text=value.toString(16).padStart(2,'0')
  return hexOptions.uppercase?text.toUpperCase():text
}
function selectCell(address:number){selectedCell.value=address}
const highlighted=computed(()=>p.visible?highlightSource(source.value):'')
watch(()=>p.visible,show=>{if(show)syncScroll()},{flush:'post'})
function escapeHtml(value:string){return value.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;')}
function highlightSource(value:string){
  const token=/(#.*|"(?:\\.|[^"\\])*"|\b0[xX][0-9a-fA-F]+\b|\b[0-9]+\b|\b(?:home|hex|str|call|goto|adr_of|adr_arith|org|backup|is|addrcopy|loop880|loop580|backup880|backup580|setup_loop|l_bytes|setlr|di|rt|pop|sp)\b)/g
  return value.split('\n').map(line=>{
    // A long hex directive needs a single run of colour, not one element per byte.
    let result='',last=0,previous=''
    for(const match of line.matchAll(token)){
      const index=match.index??0
      const gap=line.slice(last,index)
      const text=match[0],className=text.startsWith('#')?'comment':text.startsWith('"')?'string':/^\d|^0x/i.test(text)?'number':'keyword'
      if(previous===className && !gap.trim())result+=gap
      else {
        if(previous)result+='</span>'
        result+=escapeHtml(gap)+`<span class="${className}">`
      }
      result+=escapeHtml(text)
      previous=className
      last=index+text.length
    }
    return result+(previous?'</span>':'')+escapeHtml(line.slice(last))
  }).join('\n')+'\n'
}
function syncScroll(){
  if(!sourceEditor.value||!highlightLayer.value)return
  highlightLayer.value.scrollTop=sourceEditor.value.scrollTop
  highlightLayer.value.scrollLeft=sourceEditor.value.scrollLeft
}
function updateCursor(){
  const editor=sourceEditor.value
  if(!editor)return
  const before=editor.value.slice(0,editor.selectionStart)
  cursorLine.value=before.split('\n').length
  cursorColumn.value=before.length-(before.lastIndexOf('\n')+1)+1
}
async function compile(){
  if(pending.value)return
  const submitted=source.value
  const parsedBase=Number.parseInt(baseText.value.trim().replace(/^0x/i,''),16)
  if(!Number.isInteger(parsedBase) || parsedBase<0 || parsedBase>0xffffff){error.value='Web.Invalid';return}
  pending.value=true
  try{
    await act(async()=>{
      const result=await p.client.tool('ropCompilerCompile',submitted,parsedBase)
      state.value=result
      if(source.value===submitted && result.source===submitted){sourceDirty.value=false;baseDirty.value=false;baseText.value=result.base.toString(16).toUpperCase().padStart(5,'0');selectedCell.value=null}
    })
  }finally{pending.value=false}
}
async function loadDatabase(fileName=''){
  if(pending.value)return
  const submitted=database.value
  pending.value=true
  try{
    await act(async()=>{
      state.value=fileName
        ? await p.client.tool('ropCompilerDatabaseLoadNamed',submitted,fileName)
        : await p.client.tool('ropCompilerDatabaseLoad',submitted)
      if(database.value===submitted){
        databaseDirty.value=false
        selectedCell.value=null
      }
    })
  }finally{pending.value=false}
}
function chooseDatabase(){databaseFile.value?.click()}
async function readDatabaseFile(event:Event){
  const input=event.target as HTMLInputElement
  const file=input.files?.[0]
  if(!file)return
  input.value=''
  const token=++fileRead
  try{
    const text=await file.text()
    if(token!==fileRead)return
    database.value=text
    databaseDirty.value=true
    error.value=''
    await loadDatabase(file.name)
  }catch{if(token===fileRead)error.value='Web.Invalid'}
}
function clearDraft(){
  ++fileRead
  database.value=''
  databaseDirty.value=true
  error.value=''
}
function resetSource(){
  if(pending.value)return
  source.value=''
  sourceDirty.value=true
  cursorLine.value=1
  cursorColumn.value=1
  selectedCell.value=null
  void clearOutput()
}
async function copyText(value:string){
  try{await navigator.clipboard.writeText(value)}catch{error.value='Web.DebugFailed'}
}
function copySource(){void copyText(source.value)}
function copyHex(){void copyText(output.value)}
async function clearOutput(){
  if(pending.value)return
  pending.value=true
  try{await act(async()=>{state.value=await p.client.tool('ropCompilerClearOutput');selectedCell.value=null})}finally{pending.value=false}
}
function keydown(event:KeyboardEvent){
  if(!p.focused)return
  if(!p.visible)return
  if(event.key==='F5' || (event.ctrlKey && event.key==='Enter')){event.preventDefault();void compile()}
}
function diagnosticLabel(severity:string){return severity==='error'?t('RopCompiler.DiagError'):severity==='warning'?t('RopCompiler.DiagWarning'):''}
function diagnosticLine(line:number){return line?format('RopCompiler.DiagLine',line):''}
async function unloadDatabase(){
  if(pending.value)return
  pending.value=true
  try{
    await act(async()=>{state.value=await p.client.tool('ropCompilerDatabaseUnload');databaseDirty.value=!!database.value.trim();selectedCell.value=null})
  }finally{pending.value=false}
}
function inject(){void act(()=>p.client.tool('ropCompilerInject'))}
onMounted(()=>window.addEventListener('keydown',keydown))
onBeforeUnmount(()=>window.removeEventListener('keydown',keydown))
</script>

<template>
<section class="tools compiler-page" id="panel-ropCompiler" aria-labelledby="tab-ropCompiler" role="tabpanel">
  <div class="compiler-toolbar">
    <div class="compiler-actions">
      <button class="primary" :disabled="pending" @click="compile">{{t('RopCompiler.Compile')}}</button>
      <button :disabled="pending || sourceDirty || baseDirty || databaseDirty || !state?.ok || state.source!==source || !state.bytes.length" @click="inject">{{t('RopCompiler.InjectToRam')}}</button>
      <button @click="resetSource">{{t('RopCompiler.New')}}</button>
      <button :disabled="pending" @click="copySource">{{t('RopCompiler.CopySource')}}</button>
      <button :disabled="pending || !state?.bytes.length" @click="copyHex">{{t('RopCompiler.CopyHex')}}</button>
      <button :disabled="pending || !state?.bytes.length" @click="clearOutput">{{t('RopCompiler.ClearOutput')}}</button>
    </div>
    <div class="compiler-metrics" v-if="state">
      <label class="base-control">{{t('RopCompiler.Base')}} <input v-model="baseText" inputmode="text" spellcheck="false" @input="baseDirty=true"></label>
      <span>0x{{state.base.toString(16).toUpperCase().padStart(5,'0')}}</span>
      <span>{{state.bytes.length}} {{t('RopCompiler.Bytes')}}</span>
      <span :class="!state.compiled?'pending':state.ok?'ok':'bad'">{{!state.compiled?'—':state.ok?'✓':t('RopCompiler.Error')}}</span>
    </div>
  </div>

  <div class="compiler-grid">
    <div class="compiler-panel">
      <div class="panel-title"><span>{{t('RopCompiler.SourceTitle')}}</span><small>LIBCOMPILER DSL</small></div>
      <div class="source-editor">
        <pre ref="highlightLayer" aria-hidden="true" v-html="highlighted"></pre>
        <textarea ref="sourceEditor" v-model="source" :aria-label="t('RopCompiler.SourceTitle')" spellcheck="false" @input="sourceDirty=true;updateCursor()" @keyup="updateCursor" @click="updateCursor" @select="updateCursor" @scroll="syncScroll"></textarea>
      </div>
      <div class="source-status">{{format('RopCompiler.CursorStatus',cursorLine,cursorColumn,source.split('\n').length)}}</div>
    </div>
    <div class="compiler-panel">
      <div class="panel-title">
        <span>{{t('RopCompiler.OutputTitle')}}</span>
        <div class="output-tabs">
          <button :class="{chosen:outputView==='editor'}" @click="outputView='editor'">{{t('RopCompiler.TabHexEditor')}}</button>
          <button :class="{chosen:outputView==='hex'}" @click="outputView='hex'">{{t('RopCompiler.TabHexText')}}</button>
          <button :class="{chosen:outputView==='raw'}" @click="outputView='raw'">{{t('RopCompiler.TabRawBytes')}}</button>
          <button @click="hexOptionsVisible=!hexOptionsVisible">{{t('RopCompiler.ShowOptions')}}</button>
        </div>
      </div>
      <div v-if="hexOptionsVisible" class="hex-options">
        <label><input type="checkbox" v-model="hexOptions.ascii">{{t('RopCompiler.ShowAscii')}}</label>
        <label><input type="checkbox" v-model="hexOptions.dataPreview">{{t('RopCompiler.ShowDataPreview')}}</label>
        <label><input type="checkbox" v-model="hexOptions.uppercase">{{t('HexEditor.ContextMenu.UppercaseHex')}}</label>
        <label>{{t('RopCompiler.Columns')}} <select v-model.number="hexOptions.columns"><option :value="8">8</option><option :value="16">16</option><option :value="24">24</option></select></label>
      </div>
      <div v-if="outputView==='editor'" ref="hexEditor" class="hex-editor" @scroll="scrollHex" :aria-label="t('RopCompiler.TabHexEditor')">
        <div v-if="!rowCount" class="empty">{{t('RopCompiler.NoOutputHint')}}</div>
        <template v-else>
          <div class="hex-header"><span>{{t('AddressWindow.Address')}}</span><span class="hex-cells" :style="{gridTemplateColumns:'repeat('+hexOptions.columns+',2ch)'}"><span v-for="index in hexOptions.columns" :key="index">{{(index-1).toString(16).toUpperCase().padStart(2,'0')}}</span></span><span v-if="hexOptions.ascii">ASCII</span></div>
          <div :style="{height:startRow*rowHeight+'px'}"/>
          <div v-for="row in hexRows" :style="{height:rowHeight+'px'}" :key="row.address" class="hex-row">
            <span class="hex-address">{{row.address.toString(16).toUpperCase().padStart(5,'0')}}</span>
            <span class="hex-cells" :style="{gridTemplateColumns:'repeat('+hexOptions.columns+',2ch)'}"><span v-for="(cell,index) in row.cells" :key="index" :class="{empty:cell===undefined,selected:selectedCell===row.address+index}" @click="cell!==undefined && selectCell(row.address+index)">{{cell===undefined?'  ':formatByte(cell)}}</span></span>
            <span v-if="hexOptions.ascii" class="hex-ascii">{{row.ascii}}</span>
          </div>
          <div :style="{height:(rowCount-startRow-hexRows.length)*rowHeight+'px'}"/>
        </template>
        <div v-if="hexOptions.dataPreview && state?.bytes.length" class="hex-preview">{{dataPreview}}</div>
      </div>
      <textarea v-if="outputView==='hex'" class="output-editor" :aria-label="t('RopCompiler.TabHexText')" :value="output" readonly spellcheck="false"></textarea>
      <textarea v-else-if="outputView==='raw'" class="output-editor" :aria-label="t('RopCompiler.TabRawBytes')" :value="rawOutput" readonly spellcheck="false"></textarea>
    </div>
  </div>

  <div class="database-panel">
    <div class="panel-title"><span>{{t('RopCompiler.MenuDatabase')}}</span><small>{{state?.database?t('Web.DbLoaded'):t('RopCompiler.NoDatabaseStatus')}}</small></div>
    <div v-if="state && !state.database" class="database-warning">{{t('RopCompiler.NoDatabaseWarning')}}</div>
    <div v-if="state?.database" class="database-meta">
      <span v-if="state.databaseName">{{format('RopCompiler.DbFile',state.databaseName)}}</span>
      <span>{{format('RopCompiler.DbInfo',state.databaseCommands,state.databaseLabels)}}</span>
    </div>
    <div class="database-row">
      <textarea v-model="database" rows="2" :aria-label="t('RopCompiler.MenuDatabase')" spellcheck="false" placeholder="1234 command_name&#10;2000 d_label" @input="fileRead++;databaseDirty=true"></textarea>
      <div class="draft-actions">
        <button :disabled="pending" @click="chooseDatabase">{{state?.database?t('RopCompiler.ReloadDatabase'):t('Web.ReadText')}}</button>
        <button :disabled="pending || !database" @click="clearDraft">{{t('Web.ClearText')}}</button>
        <button :disabled="pending || !databaseDirty || !database.trim()" @click="loadDatabase()">{{t('RopCompiler.LoadDatabase')}}</button>
        <button v-if="state?.database" :disabled="pending" @click="unloadDatabase">{{t('RopCompiler.UnloadDatabase')}}</button>
      </div>
      <input ref="databaseFile" class="database-file" type="file" accept=".txt,.db,.map,.sym,text/plain" @change="readDatabaseFile">
    </div>
  </div>

  <div class="diagnostics" :class="{bad:state && (!state.ok || state.diagnostics.some(d=>d.severity==='error'))}">
    <div class="panel-title"><span>{{t('RopCompiler.DiagnosticsTitle')}}</span></div>
    <div v-if="state?.diagnostics.length" class="diagnostics-text"><div v-for="(diagnostic,index) in state.diagnostics" :key="index" :class="'diagnostic-'+diagnostic.severity"><span v-if="diagnosticLabel(diagnostic.severity)">{{diagnosticLabel(diagnostic.severity)}}: </span><span v-if="diagnostic.line">{{diagnosticLine(diagnostic.line)}} </span>{{diagnostic.message}}</div></div>
    <div v-else class="empty">{{t('RopCompiler.NoDiagnostics')}}</div>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
</section>
</template>

<style scoped>
.draft-actions {display:flex;flex-wrap:wrap;gap:4px;max-width:50%}
.compiler-page {display:flex;flex-direction:column;gap:10px;min-height:0;container-type:inline-size;overflow:auto}
/* Scroll the page instead of shrinking the database and editor rows under their contents. */
.compiler-page > * {flex:none}
.compiler-actions,.compiler-metrics,.output-tabs,.panel-title {flex-wrap:wrap}
.compiler-actions button,.output-tabs button,.panel-title > span {white-space:nowrap}
.compiler-toolbar,.database-row,.panel-title,.compiler-actions,.compiler-metrics,.output-tabs {display:flex;align-items:center;gap:8px}
.output-tabs {gap:4px}
.compiler-toolbar {justify-content:space-between;flex-wrap:wrap;border-bottom:1px solid var(--line);padding-bottom:8px}
.compiler-actions button.primary {background:var(--primary);color:#fff}
.compiler-metrics {color:var(--muted);font:12px ui-monospace,SFMono-Regular,Consolas,monospace}.base-control {display:flex;align-items:center;gap:4px}.base-control input {width:6em;padding:3px 5px;border:1px solid var(--outline);border-radius:4px;background:var(--surface);color:var(--text);font:inherit}
.compiler-metrics span {padding:4px 7px;background:var(--control);border-radius:5px}
.compiler-metrics .ok {color:var(--accent);background:var(--success-bg)}.compiler-metrics .bad {color:var(--danger);background:var(--danger-hover)}.compiler-metrics .pending {color:var(--muted);background:var(--control)}
.compiler-grid {display:grid;grid-template-columns:minmax(0,1.15fr) minmax(0,.85fr);gap:10px}
.compiler-panel {display:flex;flex-direction:column}
.compiler-panel,.database-panel,.diagnostics {border:1px solid var(--line);border-radius:7px;background:var(--surface);overflow:hidden;min-width:0}
.panel-title {justify-content:space-between;min-height:34px;padding:6px 9px;background:var(--hover);border-bottom:1px solid var(--line);color:var(--secondary);font-weight:600}
.panel-title small {color:var(--caption);font:11px ui-monospace,SFMono-Regular,Consolas,monospace;font-weight:400}
.output-tabs button {padding:3px 7px;margin:0;border-radius:4px;background:transparent;color:var(--muted);font-size:12px}
.output-tabs button.chosen {background:var(--selected);color:var(--accent);font-weight:600}
.source-editor {position:relative;flex:1 0 auto;min-height:265px;background:#202827;overflow:hidden}.source-status {padding:4px 9px;color:var(--caption);font:12px ui-monospace,SFMono-Regular,Consolas,monospace;background:var(--hover);border-top:1px solid var(--line)}
.source-editor pre,.source-editor textarea {position:absolute;inset:0;margin:0;padding:10px 12px;border:0;outline:0;box-sizing:border-box;overflow:auto;white-space:pre;font:13px/1.55 ui-monospace,SFMono-Regular,Consolas,monospace;tab-size:4}
.source-editor pre {color:var(--outline);pointer-events:none}
.source-editor textarea {resize:none;background:transparent;color:transparent;caret-color:#f4fff9;z-index:1;-webkit-text-fill-color:transparent}
.source-editor textarea::selection {background:#5c9d8c66}
.source-editor :deep(.keyword) {color:#7bd7c0}.source-editor :deep(.number) {color:#f5ca78}.source-editor :deep(.string) {color:#e8a8a8}.source-editor :deep(.comment) {color:var(--caption)}
.hex-options {display:flex;flex-wrap:wrap;gap:10px;padding:6px 9px;background:var(--subtle);border-bottom:1px solid var(--line);color:var(--muted);font-size:12px}.hex-options select {margin-left:4px}.hex-options input {vertical-align:middle;margin-right:4px}.output-editor {display:block;width:100%;flex:1 0 auto;height:265px;min-height:120px;box-sizing:border-box;padding:10px 12px;border:0;outline:0;resize:vertical;background:var(--field);color:var(--text);font:13px/1.55 ui-monospace,SFMono-Regular,Consolas,monospace;white-space:pre}
.hex-editor {overflow-anchor:none;flex:1 0 auto;height:265px;min-height:120px;overflow:auto;background:var(--field);color:var(--text);font:12px/1.7 ui-monospace,SFMono-Regular,Consolas,monospace}.hex-header,.hex-row {display:grid;grid-template-columns:6em minmax(39em,1fr) 8em;gap:12px;min-width:58em;padding:0 10px}.hex-header {position:sticky;top:0;background:var(--subtle);color:var(--muted);border-bottom:1px solid var(--line)}.hex-row:hover {background:var(--hover)}.hex-address {color:var(--accent)}.hex-cells {display:grid;grid-template-columns:repeat(16,2ch);gap:1ch}.hex-cells span {cursor:pointer}.hex-cells span.empty {color:transparent;cursor:default}.hex-cells span.selected {background:var(--selected);color:var(--text);border-radius:2px}.hex-ascii {color:var(--muted);white-space:pre}.hex-preview {position:sticky;bottom:0;padding:5px 10px;background:var(--subtle);border-top:1px solid var(--line);color:var(--muted)}
.database-panel {padding-bottom:8px}.database-panel .panel-title {margin-bottom:8px}.database-panel .panel-title small {max-width:45%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.database-warning {margin:0 8px 8px;padding:7px 9px;border-radius:5px;background:var(--warning-bg);color:var(--warning);font-size:12px}.database-meta {display:flex;flex-wrap:wrap;gap:8px;padding:0 8px 8px;color:var(--muted);font:12px ui-monospace,SFMono-Regular,Consolas,monospace}.database-meta span {padding:3px 6px;background:var(--control);border-radius:4px}.database-row {padding:0 8px;align-items:flex-start}.database-row textarea {flex:1;min-width:0;resize:vertical;box-sizing:border-box;font:12px/1.4 ui-monospace,SFMono-Regular,Consolas,monospace}.database-row textarea::placeholder {color:var(--dim);opacity:1}.database-file {display:none}
.database-row button {max-width:100%;overflow-wrap:anywhere}
.diagnostics {min-height:70px}.diagnostics .panel-title {border:0}.diagnostics-text,.empty {padding:4px 9px 10px;white-space:pre-wrap;font:12px/1.45 ui-monospace,SFMono-Regular,Consolas,monospace}.diagnostics-text {color:var(--accent)}.diagnostic-warning {color:var(--warning)}.diagnostic-error,.diagnostics.bad .diagnostics-text {color:var(--danger)}.empty {color:var(--caption)}
@container (max-width:760px) {
  .compiler-grid {grid-template-columns:minmax(0,1fr)}
  .source-editor {min-height:180px}
  .hex-editor,.output-editor {height:150px}
  .database-row {align-items:stretch;flex-direction:column}
  .database-row textarea {flex:none;width:100%}
  .draft-actions {max-width:none}
}
@container (max-width:440px) {
  .compiler-actions,.compiler-metrics {gap:4px}
  .output-tabs {display:grid;grid-template-columns:repeat(2,minmax(0,1fr));width:100%}
  .output-tabs button,.compiler-actions button,.panel-title > span {white-space:normal;overflow-wrap:anywhere}
}
</style>
