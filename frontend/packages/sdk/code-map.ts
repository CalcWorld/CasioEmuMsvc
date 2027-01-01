import type {CodeImageRange} from './protocol.ts'

// Interpret the core's compact ranges; no hardware IDs, ROM sizes or flash
// constants belong in either editor. A gap has no backing image destination.
export function codeToMemory(ranges:readonly CodeImageRange[],address:number):[CodeImageRange[0],number]|undefined {
  for(const [space,code,memory,size,stride] of ranges){
    const offset=(address-code)*stride
    if(offset>=0&&offset<size)return [space,memory+offset]
  }
}
export function memoryToCode(ranges:readonly CodeImageRange[],space:CodeImageRange[0],address:number):number|undefined {
  for(const [name,code,memory,size,stride] of ranges){
    const offset=address-memory
    if(name===space&&offset>=0&&offset<size)return code+Math.floor(offset/stride)
  }
}
