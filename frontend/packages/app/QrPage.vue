<script setup lang="ts">
import {copyText} from './clipboard'
import {ref,shallowRef} from 'vue'
import type {DebugTools} from '../sdk'
import {useStream,useActions,type Panel} from './debug'
import {t,format} from './i18n'

const p=defineProps<Panel>()
const data=shallowRef<DebugTools['qr']>()
const {act,error}=useActions()
const decoder=new TextDecoder()
const copied=ref(-1)
useStream(p.client,'qr',15,()=>p.visible?[]:undefined,value=>data.value=value,error)
function copy(id:number,content:string){
  void act(async()=>{
    await copyText(content)
    copied.value=id
    setTimeout(()=>copied.value=-1,1200)
  })
}
function link(text:string){
  try{
    const url=new URL(text)
    if(['http:','https:'].includes(url.protocol))return url.href
  }catch{}
}
</script>
<template>
<section class="tools" role="tabpanel" id="panel-qr" aria-labelledby="tab-qr">
  <p v-if="error" role="alert">{{t(error)}}</p>
  <template v-if="data">
    <div class="bar">
      <b>{{format('QrCode.StatusFmt',t(data.active?'QrCode.Active':'QrCode.Inactive'))}}</b>
      <span>{{format('QrCode.CompleteFmt',t(data.complete?'QrCode.Yes':'QrCode.No'))}}</span>
      <span>{{format('QrCode.VersionFmt',data.version)}}</span>
      <span>{{format('QrCode.LengthFmt',data.data.length)}}</span>
    </div>
    <div class="bar" v-if="data.pages">
      {{format('QrCode.RealRomProgressFmt',data.current,data.pages,data.lengths.filter(Boolean).length,data.pages)}}
      <progress :value="data.lengths.filter(Boolean).length" :max="data.pages"/>
    </div>
    <div class="sub">
      <b>{{t('QrCode.Current')}}</b>
      <p v-if="!data.active">{{t('QrCode.NoCurrent')}}</p>
      <template v-else-if="!data.complete">
        <p>{{t('QrCode.IncompleteCapture')}}</p><code>{{decoder.decode(data.partial)}}</code>
      </template>
      <template v-else>
        <pre>{{decoder.decode(data.data)}}</pre>
        <div class="bar">
          <button @click="copy(0,decoder.decode(data.data))">{{copied===0?'✓':t('QrCode.Copy')}}</button>
          <a v-if="link(decoder.decode(data.data))" :href="link(decoder.decode(data.data))" target="_blank" rel="noopener noreferrer">{{t('QrCode.OpenUrl')}}</a>
        </div>
      </template>
    </div>
    <h4>{{format('QrCode.HistoryFmt',data.history.length)}}</h4>
    <details class="sub" v-for="[id,v,bytes] in data.history.slice().reverse()" :key="id">
      <summary>{{format('QrCode.HistoryEntryFmt',id,v,bytes.length)}}</summary>
      <pre>{{decoder.decode(bytes)}}</pre>
      <div class="bar">
        <button @click="copy(id,decoder.decode(bytes))">{{copied===id?'✓':t('QrCode.Copy')}}</button>
        <a v-if="link(decoder.decode(bytes))" :href="link(decoder.decode(bytes))" target="_blank" rel="noopener noreferrer">{{t('QrCode.OpenUrl')}}</a>
      </div>
    </details>
  </template>
</section>
</template>
<style scoped>
pre {white-space:pre-wrap;overflow-wrap:anywhere;max-height:12em}
.tools .bar {gap:12px}
</style>
