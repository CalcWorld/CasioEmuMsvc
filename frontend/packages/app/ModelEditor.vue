<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import type { Rect } from '../sdk'
import { normalizeBinding } from '../sdk/input'
import { bindingName, kikoHex, loadEditorModel, reloadEditorJson, ModelEditError, saveEditorModel, type EditorModel } from '../sdk/modelEditor'
import EditorRect from './EditorRect.vue'
import ExtraKeyInput from './ExtraKeyInput.vue'
import ModelEditorPreview from './ModelEditorPreview.vue'
import { t } from './i18n'

const props=defineProps<{id:string,actions:string[],running:boolean,romNames?:string[]}>()
const emit=defineEmits<{back:[],saved:[],reloaded:[],reveal:[],remove:[],clone:[]}>()
type Tab='options'|'general'|'keys'|'sprites'|'status'
const tab=ref<Tab>('general'), model=ref<EditorModel>(), original=shallowRef<EditorModel>()
const loading=ref(true), saving=ref(false), saved=ref(false), problem=ref<ModelEditError>()
const keyIndex=ref(-1), spriteName=ref(''), statusName=ref(''), query=ref(''), statusQuery=ref('')
const capture=ref(false), captureField=ref<HTMLElement>(), binding=ref<HTMLInputElement>()
const heading=ref<HTMLElement>(), tabs=ref<HTMLElement>(), confirmation=ref<HTMLDialogElement>()
const extraDetails=ref<HTMLDetailsElement>()
const confirmAction=ref<'back'|'revert'|'reload'|'json'|'clone'>('back')
const keyText=ref('')
const copy=(m:EditorModel):EditorModel=>JSON.parse(JSON.stringify(m))
function fingerprint(m:EditorModel|undefined) {
  return m && JSON.stringify([m.general,m.boardPath,m.extra,m.keys.map(k=>[k.kiko,k.keyname,k.rect]),
    m.sprites.map(s=>[s.source,s.dest]),m.status.map(s=>s.index)])
}
const dirty=computed(()=>fingerprint(model.value)!==fingerprint(original.value))
const selectedKey=computed(()=>model.value?.keys[keyIndex.value])
const status=computed(()=>model.value?.status.find(s=>s.name===statusName.value))
const statusChanged=computed(()=>status.value?.index!==original.value?.status.find(s=>s.name===statusName.value)?.index)
const selectedSprite=computed(()=>model.value?.sprites.find(s=>s.name===(tab.value==='status'?
  (statusChanged.value?'':statusName.value):spriteName.value)))
type ExtraPair=EditorModel['extra'][number]
const extraIds=new WeakMap<ExtraPair,number>()
let nextExtraId=0
const editedExtra=new Set<number>()
const checkedExtra=ref(new Set<number>())
function extraId(pair:ExtraPair) {
  let id=extraIds.get(pair)
  if(id===undefined){id=++nextExtraId;extraIds.set(pair,id)}
  return id
}
const extraCounts=computed(()=>{
  const counts=new Map<string,number>()
  for(const [key] of model.value?.extra??[]){
    const name=key.trim()
    counts.set(name,(counts.get(name)??0)+1)
  }
  return counts
})
function invalidKey(pair:ExtraPair) {
  const name=pair[0].trim()
  return !name || (extraCounts.value.get(name)??0)>1
}
const invalidExtra=computed(()=>model.value?.extra.some(invalidKey)??false)
function extraOptions(pair:ExtraPair) {
  const own=pair[0].trim()
  return (model.value?.knownExtraKeys??[]).filter(key=>(extraCounts.value.get(key)??0)-Number(key===own)===0)
}
function editExtraKey(pair:ExtraPair,text:string) {
  if(pair[0]===text) return
  pair[0]=text
  const id=extraId(pair)
  editedExtra.add(id)
  checkedExtra.value.delete(id)
}
function finishExtra(pair:ExtraPair) {
  const id=extraId(pair)
  if(editedExtra.has(id)&&invalidKey(pair)) checkedExtra.value.add(id)
}
function finishExtraValue(pair:ExtraPair) {
  editedExtra.add(extraId(pair))
  finishExtra(pair)
}
async function checkExtras() {
  const bad=model.value?.extra.filter(invalidKey)??[]
  for(const pair of bad) checkedExtra.value.add(extraId(pair))
  chooseTab('general')
  await nextTick()
  if(extraDetails.value) extraDetails.value.open=true
  extraDetails.value?.querySelector<HTMLInputElement>('[aria-invalid=true]')?.focus()
}
const validNumbers=computed(()=>{
  const m=model.value
  return !m || [m.general.hardware,m.general.csrMask,m.general.pdValue,...m.general.ink,
    ...m.keys.flatMap(k=>[k.kiko,...k.rect]),...m.sprites.flatMap(s=>[...s.source,...s.dest]),
    ...m.status.map(s=>s.index)].every(Number.isInteger)
})
const duplicateBinding=computed(()=>{
  const key=selectedKey.value?.keyname
  return key && model.value?.keys.some((item,i)=>i!==keyIndex.value && normalizeBinding(item.keyname)===normalizeBinding(key))
})
const title=computed(()=>model.value?.general.name||original.value?.general.name||t('Web.Editor.Title'))
const hardware=computed(()=>model.value?.hardwareOptions.find(([id])=>id===model.value?.general.hardware)?.[1])
const sections=computed<Tab[]>(()=>['general','keys',model.value?.board?'status':'sprites','options'])
const filteredKeys=computed(()=>model.value?.keys.map((key,index)=>({key,index}))
  .filter(({key})=>(key.keyname+' '+kikoHex(key.kiko)).toLowerCase().includes(query.value.trim().toLowerCase())))
const filteredStatus=computed(()=>model.value?.status.filter(s=>s.name.toLowerCase().includes(statusQuery.value.trim().toLowerCase())))
const vecLabels=['X','Y','W','H']
const pathFields=[['interfacePath','InterfacePath'],['romPath','RomPath'],['flashPath','FlashDumpPath']] as const
const toggles=[['real','RealRom'],['sampleRom','SampleRom'],['newScreen','NewRenderMethod'],['legacyKo','LegacyKO']] as const
const color=computed(()=>{
  const rgb=model.value?.general.ink??[0,0,0]
  return '#'+rgb.map(n=>Math.max(0,Math.min(255,n)).toString(16).padStart(2,'0')).join('')
})

function setData(data:EditorModel) {
  original.value=data
  model.value=copy(data)
  editedExtra.clear()
  checkedExtra.value.clear()
  if (keyIndex.value>=data.keys.length) keyIndex.value=-1
  if (!data.sprites.some(s=>s.name===spriteName.value))
    spriteName.value=data.sprites.find(s=>s.name!=='rsd_interface')?.name??data.sprites[0]?.name??''
  if (!data.status.some(s=>s.name===statusName.value)) statusName.value=data.status[0]?.name??''
}
async function load() {
  loading.value=true
  saved.value=false
  problem.value=undefined
  try {setData(await loadEditorModel(props.id))}
  catch (e) {problem.value=e instanceof ModelEditError?e:new ModelEditError('request')}
  finally {loading.value=false}
}
async function save(fromJson=false) {
  if (!model.value || saving.value || (!fromJson && (!dirty.value || !validNumbers.value))) return
  if (!fromJson && invalidExtra.value) {void checkExtras();return}
  saving.value=true
  saved.value=false
  problem.value=undefined
  try {
    setData(fromJson ? await reloadEditorJson(props.id) : await saveEditorModel(props.id,model.value))
    if (fromJson) {
      tab.value='general'
      keyIndex.value=-1
      emit('reloaded')
    } else saved.value=true
    emit('saved')
  } catch (e) {problem.value=e instanceof ModelEditError?e:new ModelEditError('request')}
  finally {saving.value=false}
}
function confirm(action:typeof confirmAction.value) {
  if (saving.value) return
  if (!dirty.value) {
    if (action==='back') emit('back')
    else if (action==='clone') emit('clone')
    else if (action==='json') void save(true)
    else if (action==='reload') void load()
    return
  }
  confirmAction.value=action
  confirmation.value?.showModal()
}
function confirmProceed() {
  confirmation.value?.close()
  if (confirmAction.value==='back') emit('back')
  else if (confirmAction.value==='json') void save(true)
  else if (confirmAction.value==='reload') void load()
  else if (original.value) {
    setData(original.value)
    if (confirmAction.value==='clone') emit('clone')
    problem.value=undefined
    saved.value=false
  }
}
function discardOnClose(){
  // A desktop launcher may be hidden and later reopened.
  if (dirty.value && original.value) setData(original.value)
}
function beforeUnload(event:BeforeUnloadEvent) {
  if (!dirty.value) return
  event.preventDefault()
  event.returnValue=''
}
defineExpose({discardOnClose,isSaving:()=>saving.value,isDirty:()=>dirty.value,requestBack:()=>confirm('back')})
onMounted(()=>{heading.value?.focus({preventScroll:true});void load()})
watch(dirty,value=> {
  if (value) window.addEventListener('beforeunload',beforeUnload)
  else window.removeEventListener('beforeunload',beforeUnload)
})
onBeforeUnmount(()=>window.removeEventListener('beforeunload',beforeUnload))
watch([keyIndex,model],()=>{keyText.value=selectedKey.value?kikoHex(selectedKey.value.kiko):''},{immediate:true})
function chooseTab(next:Tab) {tab.value=next;capture.value=false}
function tabNav(event:KeyboardEvent) {
  const i=sections.value.indexOf(tab.value), n=sections.value.length
  const next=event.key==='ArrowRight'?(i+1)%n:event.key==='ArrowLeft'?(i+n-1)%n:
    event.key==='Home'?0:event.key==='End'?n-1:undefined
  if (next===undefined) return
  event.preventDefault()
  chooseTab(sections.value[next])
  void nextTick(()=>tabs.value?.querySelector<HTMLButtonElement>('[aria-selected=true]')?.focus())
}
function pickKey(i:number) {
  if (saving.value) return
  keyIndex.value=i
  chooseTab('keys')
}
function moveKey(i:number,r:Rect) {
  const a=model.value?.keys[i]
  if (a && !model.value?.board && !saving.value) a.rect=r
}
function moveSprite(r:Rect) {
  if (selectedSprite.value && !model.value?.board && !saving.value) selectedSprite.value.dest=r
}
function updateCode(e:Event) {
  if (!selectedKey.value || model.value?.board) return
  keyText.value=(e.currentTarget as HTMLInputElement).value
  const text=keyText.value.trim()
  selectedKey.value.kiko=/^(?:0x)?[\da-f]{1,2}$/i.test(text) ? parseInt(text,16) : Number.NaN
}
function finishCode() {
  if (selectedKey.value && Number.isFinite(selectedKey.value.kiko)) keyText.value=kikoHex(selectedKey.value.kiko)
}
function keyCapture() {
  capture.value=true
  void nextTick(()=>captureField.value?.focus())
}
function record(e:KeyboardEvent) {
  if (e.key==='Tab') {capture.value=false;return}
  e.preventDefault()
  if (e.key!=='Escape' && selectedKey.value) {
    const name=bindingName(e)
    if (!name) return
    selectedKey.value.keyname=name
  }
  capture.value=false
  void nextTick(()=>binding.value?.focus())
}
function updateInk(e:Event) {
  const hex=(e.currentTarget as HTMLInputElement).value.slice(1)
  if (model.value) model.value.general.ink=[0,2,4].map(i=>parseInt(hex.slice(i,i+2),16)) as [number,number,number]
}
const errors:Record<string,string> = {
  'not-found':'NotFound', 'stale':'Stale', 'starting':'Starting',
  'load':'LoadError','save':'SaveError','asset':'AssetError',
  'rom-format':'RomFormatError','flash-fx5800p':'Fx5800pFlashError','flash-eps':'EpsFlashError','screen':'ScreenFormatError',
  'integer':'RangeError','range':'RangeError','rectangle':'RectError',
  'extra':'ExtraError','reload-json':'ReloadError',
  'kiko-conflict':'KeyConflict','board-readonly':'BoardKeys','missing-board':'MissingBoard'
}
const fieldLabel:Record<string,string> = {
  name:'ModelEditor.Name',hardware:'ModelEditor.HardwareType',kiko:'ModelEditor.KIKO',
  csrMask:'ModelEditor.CsrMask',pdValue:'ModelEditor.PdValue',keyRect:'Web.Editor.KeyRect',
  spriteDest:'Web.Editor.DestRect',spriteSource:'Web.Editor.SourceRect',statusIndex:'Web.Editor.Index',
  boardPath:'Web.Editor.BoardPath',interfacePath:'ModelEditor.InterfacePath',romPath:'ModelEditor.RomPath',flashPath:'ModelEditor.FlashDumpPath'
}
</script>

<template>
  <main class="model-editor">
    <header class="editor-bar">
      <div class="editor-bar-inner">
        <button class="tool-action editor-back" :aria-label="t('Web.LocalModels')" type="button" @click="confirm('back')" :disabled="saving">
          <span aria-hidden="true">←</span><span>{{ t('Web.LocalModels') }}</span>
        </button>
        <div class="editor-heading">
          <h1 ref="heading" tabindex="-1">{{ title }}</h1>
          <p v-if="model" :title="model.folder">{{ model.folder }} <span v-if="hardware">· {{ hardware }}</span></p>
        </div>
        <div class="editor-actions" :class="{dirty}">
          <span class="change-state" role="status" :class="{changed:dirty}">
            {{ dirty?t('Web.Editor.Changed'):saved?t('Web.Editor.Saved'):'' }}
          </span>
          <button class="tool-action revert" type="button" @click="confirm('revert')" :disabled="saving||!dirty">
            {{ t('Web.Editor.Revert') }}
          </button>
          <button class="tool-action primary save" type="button" @click="save()" :disabled="!dirty||!validNumbers||saving||loading">
            {{ t(saving?'Web.Editor.Saving':saved&&!dirty?'Web.Editor.Saved':'Button.Save') }}
          </button>
        </div>
      </div>
    </header>

    <div v-if="loading||!model" class="editor-empty">
      <p v-if="loading" role="status">{{ t('Web.Editor.Loading') }}</p>
      <template v-else>
        <p role="alert">{{ t('Web.Editor.'+(errors[problem?.code??'']??'LoadError')) }}</p>
        <p v-if="problem?.detail" class="native-detail">{{ problem.detail }}</p>
        <button class="tool-action" @click="load">{{ t('Button.Refresh') }}</button>
      </template>
    </div>

    <div v-else class="editor-grid" :class="'in-'+tab">
      <nav ref="tabs" class="editor-tabs" role="tablist" :aria-label="t('Web.Editor.Title')" @keydown="tabNav">
        <button v-for="item in sections" :id="'model-editor-tab-'+item" :key="item" type="button" role="tab"
          :tabindex="item===tab?0:-1" aria-controls="model-editor-panel" :aria-selected="item===tab"
          @click="chooseTab(item)">
          {{ t(item==='options'?'HexEditor.Options':'Web.Editor.Tab.'+item) }}
        </button>
      </nav>

      <ModelEditorPreview :id="id" :model="model" :tab="tab" :selected-key="keyIndex"
        :selected-sprite="selectedSprite" :active="!saving" @select="pickKey" @move-key="moveKey" @move-sprite="moveSprite"/>

      <section id="model-editor-panel" role="tabpanel" :aria-labelledby="'model-editor-tab-'+tab" class="editor-inspector">
        <div v-if="problem" class="editor-alert" role="alert">
          <div><b v-if="fieldLabel[problem.field]">{{ t(fieldLabel[problem.field]) }}: </b>{{ t('Web.Editor.'+(errors[problem.code]??'SaveError')) }}</div>
          <p v-if="problem.detail" class="native-detail">{{ problem.detail }}</p>
          <button v-if="problem.code==='stale'" class="tool-action" type="button" @click="confirm('reload')">{{ t('Button.Refresh') }}</button>
        </div>
        <p v-else-if="!validNumbers" class="editor-alert" role="status">{{ t('Web.Editor.RangeError') }}</p>
        <p v-if="running" class="editor-note running-note">{{ t('Web.Editor.NextLaunch') }}</p>
        <fieldset class="inspector-fields" :disabled="saving">
          <div v-if="tab==='options'" class="model-operations">
            <button v-if="model.hasJson" class="tool-action reload-json" type="button" @click="confirm('json')">{{ t('Web.Editor.ReloadJson') }}</button>
            <button v-if="actions.includes('reveal')" class="tool-action" type="button" @click="emit('reveal')">{{ t('StartupUI.Reveal') }}</button>
            <button class="tool-action clone-model" type="button" @click="confirm('clone')">{{ t('Web.CloneModel') }}</button>
            <button class="tool-action stop" type="button" @click="emit('remove')">{{ t('Web.DeleteModel') }}</button>
          </div>
          <template v-else-if="tab==='general'">
            <div class="panel-intro">
              <h2>{{ t('Web.Editor.Tab.general') }}</h2>
              <span class="type-note">{{ t(model.board?'Web.Editor.Board':'Web.Editor.Raster') }}</span>
            </div>
            <div class="form-grid">
              <label class="field">{{ t('ModelEditor.Name') }}
                <input v-model="model.general.name" type="text" autocomplete="off">
              </label>
              <label class="field">{{ t('ModelEditor.HardwareType') }}
                <select v-model.number="model.general.hardware">
                  <option v-for="[id,label] in model.hardwareOptions" :key="id" :value="id">{{ label }}</option>
                </select>
              </label>
            </div>
            <div v-if="romNames?.length && model.general.romPath===original?.general.romPath && model.general.flashPath===original?.general.flashPath" class="rom-names">
              {{ t('Web.Editor.UseRomName') }}
              <a v-for="name in romNames" :key="name" href="#"
                @click.prevent="!saving && (model.general.name=name)">{{ name }}</a>
            </div>
            <fieldset class="asset-fields">
              <legend>{{ t('Web.Editor.Files') }}</legend>
              <label v-for="[field,key] in pathFields" :key="field" class="field">{{ t('ModelEditor.'+key) }}
                <input v-model="model.general[field]" class="path" type="text" autocomplete="off" spellcheck="false">
              </label>
              <p v-if="model.general.interfacePath!==original?.general.interfacePath" class="editor-note">
                {{ t('Web.Editor.PanelAfterSave') }}
              </p>
              <label v-if="model.board" class="field">{{ t('Web.Editor.BoardPath') }}
                <input v-model="model.boardPath" class="path" type="text" autocomplete="off" spellcheck="false">
              </label>
              <p v-if="model.board && !model.boardSource && model.boardPath===original?.boardPath" class="editor-note">{{ t('Web.Editor.MissingBoard') }}</p>
            </fieldset>
            <details class="editor-details">
              <summary>{{ t('Web.Editor.Advanced') }}</summary>
              <div class="form-grid">
                <label class="field">{{ t('ModelEditor.CsrMask') }}
                  <input v-model.number="model.general.csrMask" type="number" min="0" step="1">
                </label>
                <label class="field">{{ t('ModelEditor.PdValue') }}
                  <input v-model.number="model.general.pdValue" type="number" min="0" step="1">
                </label>
                <label class="field ink">{{ t('ModelEditor.InkColor') }}
                  <span><input type="color" :value="color" @input="updateInk"><code>{{ color }}</code></span>
                </label>
              </div>
              <div class="flags">
                <label v-for="[field,key] in toggles" :key="field" class="check-field">
                  <input v-model="model.general[field]" type="checkbox">{{ t('ModelEditor.'+key) }}
                </label>
              </div>
            </details>
            <details ref="extraDetails" class="editor-details">
              <summary>{{ t('Web.Editor.Extra') }}</summary>
              <div v-for="(pair,i) in model.extra" :key="extraId(pair)" class="extra-row field">
                <ExtraKeyInput :model-value="pair[0]" :options="extraOptions(pair)"
                  :invalid="checkedExtra.has(extraId(pair))&&invalidKey(pair)"
                  @update:model-value="editExtraKey(pair,$event)" @finish="finishExtra(pair)"/>
                <input v-model="pair[1]" :aria-label="t('Web.Editor.ParamValue')" :placeholder="t('Web.Editor.ParamValue')" spellcheck="false"
                  @change="finishExtraValue(pair)" @blur="finishExtra(pair)">
                <button type="button" class="tool-action" :aria-label="t('Rop.Remove')" @click="model.extra.splice(i,1)">×</button>
              </div>
              <button type="button" class="tool-action" @click="model.extra.push(['',''])">＋ {{ t('Web.Editor.AddParam') }}</button>
            </details>
          </template>

          <template v-else-if="tab==='keys'">
            <div class="panel-intro">
              <h2>{{ t('Web.Editor.Tab.keys') }}</h2>
              <code v-if="selectedKey" class="key-badge">{{ kikoHex(selectedKey.kiko) }}</code>
              <span v-else class="type-note">{{ model.keys.length }}</span>
            </div>
            <template v-if="selectedKey">
              <label class="field" for="editor-key-binding">{{ t('Web.Editor.Binding') }}</label>
              <div class="binding-row">
                <input id="editor-key-binding" ref="binding" v-model="selectedKey.keyname" type="text" autocomplete="off" spellcheck="false">
                <button class="tool-action" type="button" @click="keyCapture">{{ t('Web.Editor.Capture') }}</button>
                <button v-if="selectedKey.keyname" class="tool-action" type="button" @click="selectedKey.keyname=''">{{ t('Web.Editor.Clear') }}</button>
              </div>
              <div v-if="capture" ref="captureField" class="capture-field" tabindex="0" @keydown.stop="record" @blur="capture=false">
                {{ t('Web.Editor.PressKey') }}
              </div>
              <p v-if="duplicateBinding" class="editor-note">{{ t('Web.Editor.BindingConflict') }}</p>
              <div v-if="model.board" class="readonly-fields">
                <p>{{ t('Web.Editor.BoardKeys') }}</p>
                <dl>
                  <div><dt>{{ t('ModelEditor.KIKO') }}</dt><dd>{{ kikoHex(selectedKey.kiko) }}</dd></div>
                  <div v-for="(axis,i) in vecLabels" :key="axis"><dt>{{ axis }}</dt><dd>{{ selectedKey.rect[i] }}</dd></div>
                </dl>
              </div>
              <template v-else>
                <label class="field code-field">{{ t('ModelEditor.KIKO') }}
                  <input class="path" :value="keyText" type="text" spellcheck="false" autocomplete="off" @input="updateCode" @blur="finishCode">
                </label>
                <EditorRect :rect="selectedKey.rect" :label="t('Web.Editor.KeyRect')" @update="moveKey(keyIndex,$event)"/>
              </template>
            </template>
            <p v-else class="editor-note">{{ t('Web.Editor.SelectKey') }}</p>
            <details class="editor-details key-list">
              <summary>{{ t('Web.Editor.FindKey') }}</summary>
              <label class="field">
                <span class="sr-only">{{ t('Web.Editor.FindKey') }}</span>
                <input v-model="query" type="search" :placeholder="t('Web.Editor.KeySearch')">
              </label>
              <div class="key-list-grid">
                <button v-for="{key,index} in filteredKeys" :key="index" class="tool-action" type="button"
                  :aria-pressed="index===keyIndex" @click="pickKey(index)">
                  <span>{{ key.keyname||t('Web.Editor.Unbound') }}</span><code>{{ kikoHex(key.kiko) }}</code>
                </button>
              </div>
              <p v-if="!filteredKeys?.length" class="editor-note">{{ t('Web.Empty') }}</p>
            </details>
          </template>

          <template v-else-if="tab==='sprites'">
            <div class="panel-intro"><h2>{{ t('Web.Editor.Tab.sprites') }}</h2><span class="type-note">{{ model.sprites.length }}</span></div>
            <label class="field">{{ t('Web.Editor.ChooseSprite') }}
              <select v-model="spriteName"><option v-for="sprite in model.sprites" :key="sprite.name">{{ sprite.name }}</option></select>
            </label>
            <template v-if="selectedSprite || spriteName==='rsd_interface'">
              <template v-for="s in model.sprites.filter(s=>s.name===spriteName)" :key="s.name">
                <EditorRect :rect="s.source" :label="t('Web.Editor.SourceRect')" @update="s.source=$event"/>
                <EditorRect :rect="s.dest" :label="t('Web.Editor.DestRect')" @update="s.dest=$event"/>
              </template>
            </template>
          </template>

          <template v-else>
            <div class="panel-intro"><h2>{{ t('Web.Editor.Tab.status') }}</h2><span class="type-note">{{ model.status.length }}</span></div>
            <p v-if="!model.status.length" class="editor-note">{{ t('Web.Empty') }}</p>
            <template v-else>
              <label class="field">{{ t('Web.Editor.FindStatus') }}
                <input v-model="statusQuery" type="search" autocomplete="off">
              </label>
              <label class="field">{{ t('Web.Editor.ChooseStatus') }}
                <select v-model="statusName">
                  <option v-if="status&&!filteredStatus?.includes(status)" :value="status.name">{{ status.name }}</option>
                  <option v-for="s in filteredStatus" :key="s.name" :value="s.name">{{ s.name }}</option>
                </select>
              </label>
              <template v-if="status">
                <label v-if="model.boardSource" class="field code-field">{{ t('Web.Editor.Index') }}
                  <input v-model.number="status.index" type="number" min="0" step="1">
                </label>
                <div v-else class="readonly-fields">
                  <p>{{ t('Web.Editor.MissingBoard') }}</p>
                  <dl><div><dt>{{ t('Web.Editor.Index') }}</dt><dd>{{ status.index }}</dd></div></dl>
                </div>
                <p v-if="statusChanged" class="editor-note">{{ t('Web.Editor.StatusAfterSave') }}</p>
                <p v-else-if="status.byte!==undefined" class="editor-note"><code>Byte {{ status.byte }} · Bit {{ status.bit }}</code></p>
              </template>
            </template>
          </template>
        </fieldset>
      </section>
    </div>

    <dialog ref="confirmation" class="editor-dialog" aria-labelledby="editor-dialog-title">
      <h2 id="editor-dialog-title">{{ t('Web.Editor.Discard') }}</h2>
      <p>{{ t('Web.Editor.DiscardHint') }}</p>
      <div>
        <button class="tool-action" type="button" autofocus @click="confirmation?.close()">{{ t('Button.Negative') }}</button>
        <button class="tool-action primary" type="button" @click="confirmProceed">{{ t('Web.Editor.Revert') }}</button>
      </div>
    </dialog>
  </main>
</template>

<style scoped>
.model-editor { min-height:100dvh; background:var(--page); color:var(--text); }
.editor-bar { display:block; position:sticky; top:0; z-index:3; padding:0; background:var(--surface); border-bottom:1px solid var(--line); }
.editor-bar-inner { display:flex; align-items:center; gap:14px; width:min(94%,1240px); min-height:68px; padding:10px 0; margin:0 auto; min-width:0; }
.editor-back { flex:none; gap:5px; }
.editor-heading { flex:1; min-width:0; }
.editor-heading h1 { font-size:21px; line-height:1.27; letter-spacing:0; overflow-wrap:anywhere; }
.editor-heading h1:focus { outline:none; }
.editor-heading p { display:block; margin:3px 0 0; color:var(--caption); font-size:12px; text-overflow:ellipsis; white-space:nowrap; overflow:hidden; }
.editor-actions { display:flex; align-items:center; gap:8px; justify-content:end; flex:none; }
.change-state { color:var(--muted); font-size:13px; }
.change-state.changed { color:var(--warning); }
.editor-grid { width:min(94%,1240px); margin:20px auto 36px; display:grid; grid-template-columns:minmax(225px,.74fr) minmax(0,1fr);
  grid-template-areas:"preview tabs" "preview inspector"; grid-template-rows:auto minmax(0,1fr); gap:0 16px; align-items:start; }
.editor-grid>.editor-preview { grid-area:preview; position:sticky; top:84px; }
.model-operations {
  display:grid;
  grid-template-columns:repeat(auto-fit,minmax(min(100%,max(180px,calc(50% - 6px))),1fr));
  gap:12px;
}
.editor-tabs { grid-area:tabs; overflow-x:auto; margin:0; padding:0 18px; border:1px solid var(--line); background:var(--surface); border-radius:6px 6px 0 0; gap:20px; }
.editor-tabs button { padding:12px 2px; min-height:46px; }
.editor-tabs button[aria-selected=true] { color:var(--accent); border-color:var(--primary); font-weight:600; }
.editor-tabs button:focus-visible { outline:2px solid var(--accent); outline-offset:-2px; }
.editor-inspector { grid-area:inspector; background:var(--surface); border:1px solid var(--line); border-top:0; border-radius:0 0 6px 6px;
  min-width:0; padding:18px; display:grid; gap:14px; }
.editor-inspector h2,.editor-dialog h2 { margin:0; font-size:18px; }
.editor-empty { width:min(94%,900px); margin:24px auto; border:1px solid var(--line); padding:18px; background:var(--surface); border-radius:6px; }
.editor-empty p { margin-top:0; }
.inspector-fields { appearance:none; padding:0; margin:0; min-width:0; border:0; display:grid; gap:14px; }
.panel-intro { display:flex; min-width:0; align-items:center; justify-content:space-between; gap:8px; }
.type-note,.key-badge { color:var(--muted); font-size:12px; padding:4px 7px; border-radius:3px; background:var(--subtle); }
.key-badge { font:13px ui-monospace,monospace; color:var(--accent); }
.rom-names { display:flex; flex-wrap:wrap; align-items:center; gap:6px; color:var(--secondary); }
.rom-names a { color:var(--accent); text-decoration:underline; text-underline-offset:3px; }
.form-grid { display:grid; grid-template-columns:repeat(2,minmax(0,1fr)); gap:12px; }
.field { display:block; width:100%; min-width:0; max-width:none; margin:0; border:0; border-radius:0; background:none; padding:0; color:var(--secondary); font-weight:600; }
.field input,.field :deep(.extra-key input),.field select,.binding-row input { display:block; margin-top:5px; width:100%; min-width:0; min-height:41px; padding:7px 10px; border:1px solid var(--outline); border-radius:4px; background:var(--surface); font:inherit; color:var(--text); }
.field input:focus-visible,.field :deep(.extra-key input:focus-visible),.field select:focus-visible,.binding-row input:focus-visible,.check-field input:focus-visible { outline:2px solid var(--accent); outline-offset:1px; }
.field .path { font:13px ui-monospace,monospace; }
.field.ink { grid-column:1/-1; }
.ink span { display:flex; align-items:center; gap:8px; margin-top:5px; font-weight:400; }
.field.ink input { width:42px; margin:0; padding:3px; cursor:pointer; }
.field.extra-row { display:grid; grid-template-columns:minmax(0,3fr) minmax(0,2fr) auto; align-items:start; gap:8px; margin-bottom:8px; }
.extra-row input,.extra-row :deep(.extra-key input) { margin:0; font-weight:400; }
.field.code-field { max-width:250px; }
.asset-fields { border:0; border-top:1px solid var(--control); margin:2px 0 0; padding:9px 0 0; min-width:0; display:grid; gap:10px; }
.asset-fields legend { padding:0 9px 0 0; font-weight:600; }
.editor-note { margin:0; color:var(--muted); font-size:13px; overflow-wrap:anywhere; }
.running-note { padding:9px 10px; background:var(--subtle); border-radius:4px; }
.editor-details { border-top:1px solid var(--control); min-width:0; }
.editor-details summary { padding:10px 0; cursor:pointer; font-weight:600; color:var(--secondary); }
.flags { display:grid; grid-template-columns:repeat(2,minmax(0,1fr)); gap:8px; margin-top:12px; }
.check-field { border:0; border-radius:0; width:100%; padding:0; background:none; color:var(--secondary); }
.check-field input { width:auto; min-width:16px; min-height:16px; accent-color:var(--accent); margin:0; }
.binding-row { display:flex; flex-wrap:wrap; align-items:center; gap:8px; margin-top:-9px; }
.binding-row input { flex:1 0 110px; width:auto; margin:0; scroll-margin-top:110px; }
.capture-field { padding:10px; border:1px dashed var(--accent); border-radius:4px; background:var(--hover); }
.capture-field:focus { outline:2px solid var(--accent); }
.readonly-fields { background:var(--field); border:1px solid var(--control); border-radius:4px; padding:10px; }
.readonly-fields p { margin:0 0 8px; color:var(--muted); }
.readonly-fields dl { margin:0; display:flex; gap:8px 19px; flex-wrap:wrap; }
.readonly-fields dt { font-size:12px; color:var(--muted); }
.readonly-fields dd { margin:2px 0 0; font:14px ui-monospace,monospace; }
.key-list-grid { display:grid; grid-template-columns:repeat(auto-fill,minmax(min(120px,100%),1fr)); gap:6px; margin-top:8px; }
.key-list-grid button { justify-content:space-between; text-align:left; flex-wrap:wrap; gap:5px; overflow-wrap:anywhere; }
.key-list-grid button[aria-pressed=true] { border-color:var(--accent); background:var(--hover); }
.key-list-grid code { font-size:12px; color:var(--muted); }
.editor-alert { display:grid; gap:8px; justify-items:start; margin:0; padding:10px 12px; border:1px solid var(--danger-line); border-radius:4px; color:var(--danger); background:var(--danger-bg); }
.native-detail { margin:0; overflow-wrap:anywhere; font-size:13px; }
.sr-only { position:absolute; overflow:hidden; width:1px; height:1px; clip-path:inset(50%); white-space:nowrap; }
.editor-dialog { width:min(92vw,390px); padding:18px; border:1px solid var(--outline); border-radius:6px; color:inherit; }
.editor-dialog::backdrop { background:#0d27254d; }
.editor-dialog>div { display:flex; flex-wrap:wrap; justify-content:flex-end; gap:8px; }
@media (max-width:740px) {
  .editor-bar-inner { display:grid; grid-template-columns:auto minmax(0,1fr) auto; gap:7px; min-height:58px; }
  .editor-heading { grid-area:1/2; }
  .editor-heading h1 { font-size:16px; }
  .editor-heading p { display:none; }
  .editor-actions { grid-area:1/3; }
  .editor-actions .revert { display:none; }
  .editor-actions .change-state { position:absolute; width:1px; height:1px; overflow:hidden; clip-path:inset(50%); }
  .editor-bar-inner:has(.editor-actions.dirty) { padding-bottom:40px; }
  .editor-actions.dirty .change-state { width:auto; height:auto; left:3%; bottom:13px; clip-path:none; }
  .editor-actions.dirty .revert { display:inline-flex; position:absolute; right:3%; bottom:5px; min-height:32px; }

  .editor-back { grid-area:1/1; font-size:13px; }
  .editor-grid { margin:10px auto 20px; grid-template-columns:minmax(0,1fr);
    grid-template-areas:"tabs" "preview" "inspector"; grid-template-rows:auto auto auto; gap:8px; }
  .editor-grid>.editor-preview { position:static; }
  .editor-grid:has(.binding-row input:focus) :deep(.editor-preview:not(.is-zoomed) .preview-machine) { width:min(100%,112px) !important; }
  .editor-tabs { border-radius:6px; gap:10px; padding:0 9px; }
  .editor-tabs button { padding:8px 6px; min-height:44px; }
  .editor-inspector { border:1px solid var(--line); border-radius:6px; padding:12px; }
  .field input,.field :deep(.extra-key input),.field select,.binding-row input { font-size:16px; }
  .field .path { font-size:16px; }
  .flags { grid-template-columns:1fr; }
}
@media (max-width:360px) {
  .editor-back { min-width:40px; }
  .editor-back span:last-child { display:none; }
  .form-grid { grid-template-columns:minmax(0,1fr); }
}
</style>
