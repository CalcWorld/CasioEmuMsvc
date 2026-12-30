<script setup lang="ts">
import { defineAsyncComponent, nextTick, onBeforeUnmount, ref } from 'vue'
import { navigateMobile, pageParams } from './navigation'
import { localBackend, singleWindowHost } from '../sdk/transport'
const Launcher=defineAsyncComponent(()=>import('./Launcher.vue'))
const Device=defineAsyncComponent(()=>import('./Device.vue'))
const CpuPanel=defineAsyncComponent(()=>import('./CpuPanel.vue'))
const mobile=singleWindowHost()
const debug=localBackend?pageParams().has('debugger'):location.pathname.startsWith('/debugger')
const params=ref(pageParams())
const device=ref((localBackend || debug || location.pathname.startsWith('/emu')) && !!params.value.get('id'))
const launched=ref(!device.value)
let scroll=0
function navigate() {
  const wasHome=!device.value
  params.value=pageParams()
  device.value=(localBackend || debug || location.pathname.startsWith('/emu')) && !!params.value.get('id')
  if(!mobile)return
  if(device.value && wasHome){scroll=window.scrollY;window.scrollTo(0,0)}
  if(!device.value) {
    document.title='CasioEmu'
    if(launched.value)window.dispatchEvent(new Event('emu-return'))
    launched.value=true
    void nextTick(()=>window.scrollTo(0,scroll))
  }
}
function shortcut(event:Event) {
  event.preventDefault()
  navigateMobile((event as CustomEvent<string>).detail)
}
window.addEventListener('hashchange',navigate)
if(mobile) {
  window.addEventListener('emu-route',navigate)
  window.addEventListener('emu-shortcut',shortcut)
}
onBeforeUnmount(()=>{
  window.removeEventListener('hashchange',navigate)
  window.removeEventListener('emu-route',navigate)
  window.removeEventListener('emu-shortcut',shortcut)
})
</script>

<template>
  <div v-if="launched" v-show="!device"><Launcher :inactive="device"/></div>
  <Device v-if="device" :key="params.toString()" :id="params.get('id')!" :debug="debug" :cpu-panel="CpuPanel"/>
</template>
