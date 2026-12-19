<script setup lang="ts">
import { onBeforeUnmount, ref } from 'vue'
import { pageParams } from './navigation'
import Launcher from './Launcher.vue'
import Device from './Device.vue'
const params=ref(pageParams())
const debug = location.pathname.startsWith('/debugger')
const device = debug || location.pathname.startsWith('/emu')
function navigate() { params.value=pageParams() }
if(device) window.addEventListener('hashchange',navigate)
onBeforeUnmount(()=>window.removeEventListener('hashchange',navigate))
</script>

<template>
  <Device v-if="device && params.get('id')" :key="params.toString()" :id="params.get('id')!" :debug="debug"/>
  <Launcher v-else />
</template>
