<script setup lang="ts">
import { localBackend } from '../sdk/transport'
import { onMounted, onUnmounted, ref } from 'vue'
import { getLcdSettings, setLcdSettings, getLcdFrameRates, exportDiagnostics, saveNativeDiagnostics, type LcdSettings } from '../sdk/protocol'
import { t, languages, locale } from './i18n'
import { supportsVibration } from './haptics'
import { keyVibration, buzzerVolume, checkUpdates, stopOnClose, theme } from './preferences'
import { download } from '../renderer/capture'
import { usesNativeWindows, openLogDirectory } from './host'

const emit=defineEmits<{error:[key:string]}>()
const props=withDefaults(defineProps<{nativeFiles?:boolean,filePickerReady?:boolean}>(),{nativeFiles:false,filePickerReady:true})
const lifetime=new AbortController()
const lcd=ref<LcdSettings>()
const lcdFrameRates=ref<number[]>([])
let saved:LcdSettings|undefined
const busy=ref(false)
const native=usesNativeWindows(), exporting=ref(false), opening=ref(false)
async function openLogs() {
  if(opening.value)return
  opening.value=true
  try { await openLogDirectory() }
  catch { emit('error','Web.LogOpenFailed') }
  finally { opening.value=false }
}
async function downloadLogs() {
  if(exporting.value)return
  exporting.value=true
  try {
    if(props.nativeFiles)await saveNativeDiagnostics(lifetime.signal)
    else await download(await exportDiagnostics(),'CasioEmu-diagnostics.txt')
  } catch { if(!lifetime.signal.aborted)emit('error','Web.LogExportFailed') }
  finally { exporting.value=false }
}
async function syncLcd(next?:LcdSettings) {
  if(busy.value)return
  busy.value=true
  try {
    if(next){
      await setLcdSettings(next)
      saved=next
    }else{
      const [settings,rates]=await Promise.all([getLcdSettings(),lcdFrameRates.value.length?lcdFrameRates.value:getLcdFrameRates()])
      saved=settings
      lcdFrameRates.value=rates
    }
  } catch {
    emit('error','Web.LcdSettingsFailed')
  } finally {
    lcd.value=saved && {...saved}
    busy.value=false
  }
}
function refresh(){void syncLcd()}
onMounted(()=>{refresh();window.addEventListener('focus',refresh)})
onUnmounted(()=>{lifetime.abort();window.removeEventListener('focus',refresh)})
</script>

<template>
  <section class="settings" :aria-label="t('Web.Settings')">
    <label>
      {{ t('Ui.ChangeLang') }}
      <select name="language" v-model="locale">
        <option v-for="lang in languages" :key="lang.id" :lang="lang.id.replace('_','-')" :value="lang.id">{{ lang.name }}</option>
      </select>
    </label>
    <label>
      {{ t('Web.Theme') }}
      <select name="theme" v-model="theme">
        <option value="system">{{ t('Web.ThemeSystem') }}</option>
        <option value="light">{{ t('Web.ThemeLight') }}</option>
        <option value="dark">{{ t('Web.ThemeDark') }}</option>
      </select>
    </label>
    <label v-if="!localBackend">
      {{ t('Web.CheckUpdates') }}
      <input type="checkbox" role="switch" v-model="checkUpdates">
    </label>
    <template v-if="lcd">
      <label>
        {{ t('Web.LcdGhosting') }}
        <input name="lcdGhosting" type="checkbox" role="switch" v-model="lcd.ghosting" :disabled="busy" @change="syncLcd(lcd)">
      </label>
      <label>
        {{ t('Web.LcdFps') }}
        <select name="lcdFps" v-model="lcd.fps" :disabled="busy" @change="syncLcd(lcd)">
          <option v-for="rate in lcdFrameRates" :key="rate" :value="rate">{{ rate }} FPS</option>
        </select>
      </label>
    </template>
    <label v-if="supportsVibration">
      {{ t('Web.KeyVibration') }}
      <input type="checkbox" role="switch" v-model="keyVibration">
    </label>
    <label>
      {{ t('Web.BuzzerVolume') }}
      <span>
        <input type="range" min="0" max="100" v-model.number="buzzerVolume" :aria-valuetext="buzzerVolume+'%'">
        <output aria-hidden="true">{{ buzzerVolume }}%</output>
      </span>
    </label>
    <label v-if="!localBackend">
      {{ t('Web.StopOnClose') }}
      <input type="checkbox" role="switch" v-model="stopOnClose">
    </label>
    <div v-if="!localBackend" class="diagnostics">
      <span>{{ t('Web.Diagnostics') }}</span>
      <div>
        <button v-if="native" name="openLogs" class="tool-action" :disabled="opening" @click="openLogs">{{t('Web.OpenLogDirectory')}}</button>
        <button name="exportLogs" class="tool-action" :disabled="exporting||!props.filePickerReady" @click="downloadLogs">{{t('Web.ExportDiagnostics')}}</button>
      </div>
    </div>
  </section>
</template>

<style scoped>
.settings { background:var(--surface); border:1px solid var(--line); border-radius:6px; padding:0 18px; }
label { justify-content:space-between; flex-wrap:wrap; gap:10px; width:100%; min-height:64px;
  border:0; border-radius:0; padding:12px 0; color:inherit; }
label + label { border-top:1px solid var(--divider); }
.diagnostics { display:flex; align-items:center; justify-content:space-between; flex-wrap:wrap; gap:10px;
  min-height:64px; padding:12px 0; border-top:1px solid var(--divider); }
.diagnostics > div { display:flex; flex-wrap:wrap; gap:8px; }
.diagnostics .tool-action { white-space:normal; text-align:center; }
select, span { width:min(100%,220px); }
select { font:inherit; color:var(--secondary); background:var(--field); padding:7px 10px;
  border:1px solid var(--outline); border-radius:4px; min-height:38px; cursor:pointer; }
span { display:flex; align-items:center; gap:10px; }
output { min-width:5ch; text-align:right; font-variant-numeric:tabular-nums; }
input { accent-color:var(--accent); margin:0; cursor:pointer; }
input[type=checkbox] { appearance:none; width:40px; height:22px; background:#82918f; border-radius:14px; padding:3px; }
input[type=checkbox]::before { content:''; display:block; width:16px; height:16px; border-radius:50%; background:white; }
input:checked { background:var(--primary); }
input:checked::before { margin-left:auto; }
:is(input,select):focus-visible { outline:2px solid var(--accent); outline-offset:3px; }
@media(max-width:520px) { select, span { width:100%; } }
</style>
