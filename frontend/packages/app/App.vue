<script setup lang="ts">
import Launcher from './Launcher.vue'
import Device from './Device.vue'
const id = new URLSearchParams(location.search).get('id')
const debug = location.pathname.startsWith('/debugger')
const device = debug || location.pathname.startsWith('/emu')
</script>

<template>
  <Device v-if="id && device" :id="id" :debug="debug"/>
  <Launcher v-else />
</template>
