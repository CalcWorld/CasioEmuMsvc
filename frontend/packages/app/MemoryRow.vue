<script setup lang="ts">
import {singleWindowHost} from '../sdk/transport'
import {hex} from './debug'
import type {MemoryCell} from './memory-cells'
const mobile=singleWindowHost()
function classes(cell:MemoryCell){
  return {chosen:cell.chosen,dim:cell.dim,changed:cell.changed,pointer:cell.marker,marked:cell.label,alternate:cell.alternate,'stack-pointer':cell.sp}
}
defineProps<{cells:MemoryCell[],address:number,name:string,bits:number,ascii:boolean,canWrite:boolean}>()
const emit=defineEmits<{select:[FocusEvent,number],edit:[Event,number],finish:[number],key:[KeyboardEvent,number],context:[number],move:[number]}>()
</script>
<template>
  <div class="mem-row" @dragstart.prevent @dragover.prevent @drop.prevent>
    <b>{{hex(address,5)}}</b>
    <!-- Avoid relayout of a native text editor per byte on Android. Selection
         mounts the real input before MemoryPage focuses it on the next tick. -->
    <template v-for="(cell,k) in cells" :key="k" v-memo="[cell,canWrite,bits,name]">
      <button v-if="mobile&&!cell.chosen" type="button" class="hex-cell" :class="classes(cell)"
        :style="{visibility:cell.valid?undefined:'hidden'}" :data-addr="cell.valid?cell.a:undefined"
        :disabled="cell.v===undefined" :title="cell.title"
        :aria-label="name+' '+cell.title+' '+cell.text"
        @click="emit('move',cell.a)" @contextmenu.prevent="emit('context',cell.a)">{{cell.text}}</button>
      <input v-else
        :data-addr="cell.valid?cell.a:undefined" class="hex-cell" :style="{visibility:cell.valid?undefined:'hidden'}"
        :aria-label="name+' '+cell.addr+(cell.marker?' '+cell.marker:'')" :readonly="!canWrite"
        :disabled="cell.v===undefined" :maxlength="bits/4" spellcheck="false" autocomplete="off"
        :class="classes(cell)"
        :title="cell.title" :value="cell.text"
        @focus="emit('select',$event,cell.a)" @click="($event.target as HTMLInputElement).select()"
        @input="emit('edit',$event,cell.a)" @blur="emit('finish',cell.a)"
        @keydown="emit('key',$event,cell.a)" @contextmenu.prevent="emit('context',cell.a)">
    </template>
    <span v-if="ascii"><i v-for="(cell,k) in cells" :key="k" v-memo="[cell]"
      :style="{visibility:cell.valid?undefined:'hidden'}" :class="{changed:cell.changed,chosen:cell.chosen}"
      @click="emit('move',cell.a)">{{cell.character}}</i></span>
  </div>
</template>
