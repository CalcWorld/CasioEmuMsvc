<script setup lang="ts">
import {computed,ref,shallowRef} from 'vue'
import type {RopData} from '../sdk'
import {pasteText} from '../sdk/transport'
import type {Panel} from './debug'
import {useActions,useStream} from './debug'
import {t} from './i18n'
import {download} from '../renderer/capture'
import {useTextSource} from './useTextSource'

const p=defineProps<Panel>()
const {act,error}=useActions()
const data=shallowRef<RopData>()
const active=ref('an')
const anSize=ref(64)
const inputText=ref('')
const inputDirty=ref(false)
const customText=ref('')
const injectors=ref([{address:'',data:''}])

useStream(p.client,'rop',10,()=>p.visible?[]:undefined,value=>{
  data.value=value
  if(!inputDirty.value) inputText.value=bytesToHex(value.input)
},error)

function bytesToHex(bytes:Uint8Array){return Array.from(bytes,b=>b.toString(16).padStart(2,'0').toUpperCase()).join(' ')}
function parseHex(text:string){
  const clean=text.split(/\r?\n/).map(line=>line.split(';',1)[0]).join(' ').replace(/\s+/g,'').trim()
  if(!clean || clean.length%2 || !/^[0-9a-f]+$/i.test(clean))throw Error('invalid')
  return Uint8Array.from(clean.match(/../g)!,pair=>parseInt(pair,16))
}
function parseAddress(text:string){
  const value=Number.parseInt(text.trim().replace(/^0x/i,''),16)
  if(!Number.isInteger(value)||value<0)return NaN
  return value
}
function run(fn:()=>Promise<unknown>){void act(fn)}
function applyAn(){
  const size=Math.max(0,Math.min(1024,Math.trunc(anSize.value)))
  if(!Number.isInteger(size)){error.value='Web.Invalid';return}
  run(()=>p.client.tool('ropInputAn',size))
}
async function inject(){
  try{
    const jobs=injectors.value.map(row=>({address:parseAddress(row.address),data:parseHex(row.data)}))
    if(jobs.some(row=>!Number.isInteger(row.address)))throw Error('invalid')
    for(const row of jobs) await p.client.tool('ropInject',row.address,row.data)
  }catch{error.value='Web.Invalid';throw Error('invalid')}
}
async function loadInput(){
  try{return p.client.tool('ropLoad',parseHex(inputText.value))}
  catch{error.value='Web.Invalid';throw Error('invalid')}
}
// Reject incomplete editor saves before replacing the last working list.
// The core still parses the text. Loading never applies a list entry.
function withoutComments(text:string){return text.replace(/#[^\n]*/g,'').trim()}
function loadFile(text:string){
  const body=withoutComments(text)
  const block=/[A-Za-z0-9_]+\s*=\s*\{([^}]*)\}\s*/y
  const pair=/(?:0[xX])?[\da-fA-F]+\s*=\s*"([\da-fA-F\s]+)"\s*,?\s*/y
  if(!body)return Promise.resolve()
  while(block.lastIndex<body.length){
    const fields=block.exec(body)?.[1].trim()
    if(!fields)throw Error('Invalid list')
    pair.lastIndex=0
    while(pair.lastIndex<fields.length){
      const hex=pair.exec(fields)?.[1].replace(/\s/g,'')
      if(!hex || hex.length%2)throw Error('Invalid entry')
    }
  }
  return p.client.tool('ropCustomLoad',text)
}
const {source,input,automatic,busy,failure,preview,live,choose,selected,manual,refresh,remembered,grantFailure,toggleRemember}=
  useTextSource(()=>p.visible && active.value==='custom',loadFile)
const emptyFile=computed(()=>!withoutComments(preview.value))
function loadCustom(){return source.value?refresh():p.client.tool('ropCustomLoad',customText.value)}
function templateFile(){
  const sample='# name = {\n#   0000 = "AA BB"\n# }\n'
  void download(new Blob([sample],{type:'text/plain'}),'hc-inj.txt').catch(()=>error.value='Web.SaveFailed')
}
function addInjector(){injectors.value.push({address:'',data:''})}
function removeInjector(index:number){if(injectors.value.length>1)injectors.value.splice(index,1)}
function pasteInjector(index:number,event:MouseEvent){
  const row=injectors.value[index]
  if(!row)return
  run(async()=>{
    const text=await pasteText(event)
    if(injectors.value.includes(row))row.data=text
  })
}
function clearInjector(index:number){injectors.value[index].data=''}
const inputAddress=computed(()=>data.value?data.value.base.toString(16).toUpperCase().padStart(5,'0'):'—')
</script>

<template>
<section class="tools rop-page" id="panel-rop" aria-labelledby="tab-rop" role="tabpanel">
  <nav class="rop-tabs" role="tablist">
    <button v-for="tab in [['an','Rop.XAnMode'],['hex','Rop.InjectHex'],['input','Rop.Input'],['custom','Rop.CustomInject']]" :key="tab[0]" :aria-selected="active===tab[0]" @click="active=tab[0]">{{t(tab[1])}}</button>
  </nav>
  <div v-if="active==='an'" class="rop-form">
    <label>{{t('Rop.InputSize')}} <input v-model.number="anSize" type="number" min="0" max="1024" step="1"></label>
    <button @click="applyAn">{{t('Rop.InputAn')}}</button>
  </div>
  <div v-else-if="active==='hex'" class="rop-form">
    <div v-for="(row,index) in injectors" :key="index" class="inject-row">
      <label>0x<input v-model="row.address" inputmode="text" :aria-label="t('Rop.Address')"></label>
      <div class="inject-data">
        <div class="inject-actions">
          <button type="button" @click="pasteInjector(index,$event)">{{t('Rop.Paste')}}</button>
          <button type="button" @click="clearInjector(index)">{{t('Rop.Clear')}}</button>
        </div>
        <textarea v-model="row.data" rows="2" spellcheck="false" :aria-label="t('Rop.InjectHex')"></textarea>
      </div>
      <button v-if="injectors.length>1" @click="removeInjector(index)">−</button>
    </div>
    <div class="bar"><button @click="addInjector">＋</button><button @click="run(inject)">{{t('Rop.Inject')}}</button></div>
  </div>
  <div v-else-if="active==='input'" class="rop-form">
    <label>{{t('Rop.Address')}} <output>0x{{inputAddress}}</output></label>
    <textarea v-model="inputText" rows="6" spellcheck="false" @input="inputDirty=true"></textarea>
    <div class="bar"><button @click="run(loadInput)">{{t('Rop.LoadToInputArea')}}</button><button @click="inputDirty=false;inputText=data?bytesToHex(data.input):''">{{t('Button.Refresh')}}</button></div>
  </div>
  <div v-else class="rop-form">
    <div class="bar file-bar">
      <button :disabled="busy" @click="choose()">{{t('Web.ReadText')}}</button>
      <button @click="templateFile">{{t('Rop.Template')}}</button>
      <input ref="input" hidden type="file" @change="selected">
      <template v-if="source">
        <span>{{t('Rop.CurrentInjectFile')}} · {{source.name}}</span>
        <label v-if="live"><input v-model="automatic" type="checkbox">{{t('Rop.AutoReload')}}</label>
        <label v-if="source.remember"><input type="checkbox" :checked="remembered" :disabled="busy" @click.prevent="toggleRemember">{{t('Rop.Remember')}}</label>
        <button :disabled="busy" @click="manual">{{t('Rop.Manual')}}</button>
      </template>
    </div>
    <p v-if="grantFailure" role="alert">{{t('Rop.GrantFailed')}}</p>
    <p v-if="failure" role="alert">{{t(failure)}}</p>
    <p v-else-if="source && !busy && emptyFile" role="status">{{t('Rop.NoEntries')}}</p>
    <textarea v-if="source" readonly :value="preview" rows="7" spellcheck="false" :aria-label="source.name"></textarea>
    <textarea v-else v-model="customText" rows="7" spellcheck="false" placeholder="name = { 0000 = &quot;AA BB&quot; }"></textarea>
    <button :disabled="busy" @click="run(loadCustom)">{{t('Rop.ReloadCustomInjects')}}</button>
    <div class="rop-custom" v-if="data?.custom.length">
      <button v-for="item in data.custom" :key="item[0]" @click="run(()=>p.client.tool('ropCustomApply',item[0]))">{{item[0]}}</button>
    </div>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
</section>
</template>

<style scoped>
.rop-tabs {display:flex;gap:4px;border-bottom:1px solid var(--line);margin-bottom:12px;overflow:auto}
.rop-tabs button {border:0;border-bottom:3px solid transparent;border-radius:0;background:transparent;padding:8px 12px;white-space:nowrap}
.rop-tabs button[aria-selected=true] {border-color:var(--accent);color:var(--accent);font-weight:600}
.rop-form {display:grid;gap:10px;max-width:760px}
.rop-form label {display:flex;align-items:center;gap:6px;color:var(--muted)}
.rop-form input {width:8em}
.rop-form textarea {width:100%;box-sizing:border-box;font:14px/1.4 ui-monospace,SFMono-Regular,Consolas,monospace;resize:vertical}
.inject-row {display:grid;grid-template-columns:9em minmax(0,1fr) auto;gap:8px;align-items:start}
.inject-row label {border:1px solid var(--line);padding:6px;background:var(--panel)}
.inject-row label input {border:0;outline:0;background:transparent;width:6em;font:inherit}
.inject-data {display:grid;gap:6px;min-width:0}
.inject-actions {display:flex;gap:6px}
.bar {display:flex;gap:8px;align-items:center}
.file-bar {flex-wrap:wrap;overflow-wrap:anywhere}
.file-bar input {width:auto}
.rop-custom {display:flex;gap:8px;flex-wrap:wrap}
output {font-family:ui-monospace,SFMono-Regular,Consolas,monospace;color:var(--text)}
</style>
