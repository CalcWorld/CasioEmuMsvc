<script setup lang="ts">
import { computed } from 'vue'
import type { Entry } from '../../sdk'
import { t } from '../i18n'

const p=defineProps<{state:Entry['state'],opening?:boolean,stopPending?:boolean,bareLaunch?:boolean}>()
const emit=defineEmits<{launch:[],enter:[],stop:[]}>()
const hasInstance=computed(()=>p.state==='running'||p.state==='closing')
const primaryLabel=computed(()=>hasInstance.value?'Web.EnterShort':'StartupUI.OnlineLaunch')
const primaryDisabled=computed(()=>p.opening||(hasInstance.value&&p.stopPending)||p.state==='starting'||p.state==='closing')
</script>

<template>
  <button v-if="bareLaunch&&!hasInstance" class="tool-action primary" :disabled="primaryDisabled"
    @click="emit('launch')">{{ t(primaryLabel) }}</button>
  <div v-else class="launch-group">
    <button v-if="hasInstance" class="tool-action stop" :disabled="stopPending||state==='closing'"
      @click="emit('stop')">{{ t('CallAnalysis.Stop') }}</button>
    <button class="tool-action primary" :class="{'launch-action':!bareLaunch}" :disabled="primaryDisabled"
      @click="hasInstance?emit('enter'):emit('launch')">{{ t(primaryLabel) }}</button>
  </div>
</template>

<style scoped>
.launch-group { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-left: auto; }
</style>
