<script setup lang="ts">
import { ref } from 'vue'
import { t } from './i18n'

defineProps<{message:'Web.ConfirmExit'|'Web.ConfirmStop',discard?:boolean}>()
const emit=defineEmits<{confirm:[]}>()
const dialog=ref<HTMLDialogElement>()
function open(){
  if(!dialog.value?.open)dialog.value?.showModal()
}
function confirm(){
  dialog.value?.close()
  emit('confirm')
}
defineExpose({open})
</script>

<template>
  <dialog ref="dialog" class="launcher-dialog close-dialog" :aria-label="t(message)">
    <h2>{{ t(message) }}</h2>
    <p v-if="discard">{{ t('Web.Editor.DiscardHint') }}</p>
    <div>
      <button class="tool-action" autofocus @click="dialog?.close()">{{ t('Button.Negative') }}</button>
      <button class="tool-action primary" @click="confirm">{{ t('Button.Positive') }}</button>
    </div>
  </dialog>
</template>

<style scoped>
.close-dialog {background:var(--surface);color:var(--text)}
p {color:var(--muted);margin:8px 0}
.close-dialog div {display:flex;justify-content:flex-end;gap:8px;margin-top:20px}
button {min-width:76px}
</style>
