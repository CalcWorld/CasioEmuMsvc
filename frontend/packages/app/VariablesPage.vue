<script setup lang="ts">
import {computed,ref,shallowRef} from 'vue'
import type {DebugTools} from '../sdk'
import {useStream,hex,type Panel} from './debug'
import {t} from './i18n'

const p=defineProps<Panel>()
defineEmits<{go:[string,number]}>()
const data=shallowRef<DebugTools['variables']>(),error=ref('')
const showAddr=ref(false),showHex=ref(false),auto=ref(true),always=ref(false)
const imaginary=computed(()=>always.value || auto.value && data.value?.complex)
useStream(p.client,'variables',()=>p.focused?60:30,()=>p.visible?[]:undefined,value=>data.value=value,error)
</script>
<template>
<section role="tabpanel" class="tools" id="panel-variables" aria-labelledby="tab-variables">
  <div class="bar">
    <label><input type="checkbox" v-model="showAddr">{{t('VarWindow.ShowAddrOpt')}}</label>
    <label><input type="checkbox" v-model="showHex">{{t('VarWindow.ShowHexOpt')}}</label>
    <label><input type="checkbox" v-model="auto" :disabled="always">{{t('VarWindow.ShowImPWhenComplex')}}</label>
    <label><input type="checkbox" v-model="always">{{t('VarWindow.AlwaysShowImP')}}</label>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
  <table class="analysis-table">
    <thead><tr><th>{{t('VarWindow.Variable')}}</th>
      <template v-for="i in imaginary?2:1" :key="i">
        <th v-if="showAddr">{{t('VarWindow.Addr')}}</th>
        <th>{{t(i===1?'VarWindow.ReP':'VarWindow.ImP')}}</th>
        <th v-if="showHex">{{t('VarWindow.Hex')}}</th>
      </template>
    </tr></thead>
    <tbody><tr v-for="[name,re,im] in data?.rows" :key="name">
      <th>{{name}}</th>
      <template v-for="(part,i) in imaginary?[re,im]:[re]" :key="i">
        <td v-if="showAddr"><button v-if="part" class="addr" @click="$emit('go','data',part[0])">{{hex(part[0],5)}}</button></td>
        <td><code>{{part?.[1]??'—'}}</code></td>
        <td v-if="showHex"><code>{{part?.[2]}}</code></td>
      </template>
    </tr></tbody>
  </table>
</section>
</template>
