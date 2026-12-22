<script setup lang="ts">
import { t, languages, locale } from './i18n'
import { buzzerVolume, checkUpdates, stopOnClose } from './preferences'
</script>

<template>
  <section class="settings" :aria-label="t('Web.Settings')">
    <label>
      {{ t('Ui.ChangeLang') }}
      <select v-model="locale">
        <option v-for="lang in languages" :key="lang.id" :lang="lang.id.replace('_','-')" :value="lang.id">{{ lang.name }}</option>
      </select>
    </label>
    <label>
      {{ t('Web.CheckUpdates') }}
      <input type="checkbox" role="switch" v-model="checkUpdates">
    </label>
    <label>
      {{ t('Web.BuzzerVolume') }}
      <span>
        <input type="range" min="0" max="100" v-model.number="buzzerVolume" :aria-valuetext="buzzerVolume+'%'">
        <output aria-hidden="true">{{ buzzerVolume }}%</output>
      </span>
    </label>
    <label>
      {{ t('Web.StopOnClose') }}
      <input type="checkbox" role="switch" v-model="stopOnClose">
    </label>
  </section>
</template>

<style scoped>
.settings { background:white; border:1px solid #dde5e2; border-radius:6px; padding:0 18px; }
label { justify-content:space-between; flex-wrap:wrap; gap:10px; width:100%; min-height:64px;
  border:0; border-radius:0; padding:12px 0; color:inherit; }
label + label { border-top:1px solid #edf1ef; }
select, span { width:min(100%,220px); }
select { font:inherit; color:#30534e; background:#f5f8f7; padding:7px 10px;
  border:1px solid #d5dfdc; border-radius:4px; min-height:38px; cursor:pointer; }
span { display:flex; align-items:center; gap:10px; }
output { min-width:5ch; text-align:right; font-variant-numeric:tabular-nums; }
input { accent-color:#126e60; margin:0; cursor:pointer; }
input[type=checkbox] { appearance:none; width:40px; height:22px; background:#82918f; border-radius:14px; padding:3px; }
input[type=checkbox]::before { content:''; display:block; width:16px; height:16px; border-radius:50%; background:white; }
input:checked { background:#126e60; }
input:checked::before { margin-left:auto; }
:is(input,select):focus-visible { outline:2px solid #12796b; outline-offset:3px; }
@media(max-width:520px) { select, span { width:100%; } }
</style>
