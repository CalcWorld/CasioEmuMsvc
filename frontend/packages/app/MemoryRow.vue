<script setup lang="ts">
import {hex} from './debug'
import {memoryCellClasses,type MemoryCell} from './memory-cells'
const p=defineProps<{cells:MemoryCell[],address:number,name:string,ascii:boolean,preserveFocus:boolean,tabEntry?:number}>()
const emit=defineEmits<{context:[number],move:[number]}>()
function preserve(e:PointerEvent){if(p.preserveFocus&&e.button===0)e.preventDefault()}
</script>
<template>
  <div class="mem-row" @dragstart.prevent @dragover.prevent @drop.prevent>
    <b>{{hex(address,5)}}</b>
    <button v-for="(cell,k) in cells" :key="k" v-memo="[cell,name,preserveFocus,tabEntry===cell.a]"
      type="button" class="hex-cell" :class="memoryCellClasses(cell)" :tabindex="tabEntry===cell.a?0:-1"
      :style="{visibility:cell.valid&&!cell.chosen?undefined:'hidden'}" :data-cell-addr="cell.valid?cell.a:undefined" :data-addr="cell.valid&&!cell.chosen?cell.a:undefined"
      :disabled="cell.chosen||cell.v===undefined" :title="cell.title"
      :aria-label="name+' '+cell.title+' '+cell.text"
      @pointerdown="preserve" @focus="tabEntry===cell.a && emit('move',cell.a)" @click="emit('move',cell.a)" @contextmenu.prevent="emit('context',cell.a)">{{cell.text}}</button>
    <span v-if="ascii"><i v-for="(cell,k) in cells" :key="k" v-memo="[cell,preserveFocus]"
      :style="{visibility:cell.valid?undefined:'hidden'}" :class="{changed:cell.changed,chosen:cell.chosen}"
      @pointerdown="preserve" @click="emit('move',cell.a)">{{cell.character}}</i></span>
  </div>
</template>
