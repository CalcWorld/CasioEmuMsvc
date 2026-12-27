<script setup lang="ts">
import { t } from '../i18n'
import ActionMenu from './ActionMenu.vue'

defineProps<{transfer:boolean,actions:string[],running:boolean}>()
const emit=defineEmits<{edit:[trigger:HTMLElement],export:[],shortcut:[],reveal:[],remove:[]}>()
</script>

<template>
  <ActionMenu button-class="model-options" :label="t('HexEditor.Options')" v-slot="{trigger}">
    <button data-editor-open @click="emit('edit',trigger!)">{{t('StartupUI.Edit')}}</button>
    <button v-if="transfer" @click="emit('export')">{{t('Web.Export')}}</button>
    <button v-if="actions.includes('shortcut')" data-shortcut @click="emit('shortcut')">{{t('StartupUI.CreateShortcut')}}</button>
    <button v-if="actions.includes('reveal')" @click="emit('reveal')">{{t('StartupUI.Reveal')}}</button>
    <button class="remove" :disabled="running" @click="emit('remove')">{{t('Web.DeleteModel')}}</button>
  </ActionMenu>
</template>
