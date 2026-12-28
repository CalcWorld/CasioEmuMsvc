<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, ref, watch } from 'vue'
import type { Rect } from '../sdk'
import type { EditorKey, EditorModel, EditorSprite } from '../sdk/modelEditor'
import { panelUrl } from '../sdk'
import {panelPicture} from './panelPicture'
import { kikoHex } from '../sdk/modelEditor'
import { drawFace, geometry, isVectorPanel, position, prepareSprites, drawSprites, statusImage } from '../renderer'
import { t } from './i18n'

const props=defineProps<{
  id:string, model:EditorModel, tab:string, selectedKey:number,
  selectedSprite?:EditorSprite, active:boolean
}>()
const emit=defineEmits<{select:[number],moveKey:[number,Rect],moveSprite:[Rect]}>()
const photo=ref<HTMLImageElement>(), canvas=ref<HTMLCanvasElement>(), overlays=ref<HTMLCanvasElement>(), layer=ref<SVGSVGElement>()
const failed=ref(false), zoom=ref(false), surface=ref<HTMLElement>(), surfaceWidth=ref(0)
let observer:ResizeObserver|undefined
watch(surface,el=>{
  observer?.disconnect()
  if (!el) return
  const update=()=>{surfaceWidth.value=el.getBoundingClientRect().width}
  update()
  observer=new ResizeObserver(update)
  observer.observe(el)
})
onBeforeUnmount(()=>observer?.disconnect())
const vectorPanel=computed(()=>isVectorPanel(props.model))
const graphic=computed(()=>props.model.sprites.find(s=>s.name==='rsd_interface'))
const safeRect=(r:Rect|undefined):r is Rect=>!!r && r.every(Number.isFinite) && r[2]>0 && r[3]>0
const validSize=(r:Rect|undefined):r is Rect=>safeRect(r) && r[2]<=8192 && r[3]<=8192 && r[2]*r[3]<=16*1024*1024
const face=computed<Rect>(()=>validSize(graphic.value?.dest)?graphic.value.dest:[0,0,300,600])
const {url,failed:sourceFailed}=panelPicture(computed(()=>panelUrl(props.id,props.model.panelRevision,false)))
const defs=computed(()=>geometry(props.model.defs))
const keys=computed(()=>props.model.keys.map((key,i)=>({key,i,shape:geometry(key.shape)})).filter(({key})=>safeRect(key.rect)))
const targetKey=computed<EditorKey|undefined>(()=>props.model.keys[props.selectedKey])
const keyShape=computed(()=>geometry(targetKey.value?.shape ?? ''))
const sprite=computed(()=>(props.tab==='sprites'||props.tab==='status')&&props.selectedSprite?.name!=='rsd_interface'?props.selectedSprite:undefined)
const visibleSprite=computed(()=>sprite.value&&safeRect(sprite.value.dest)?sprite.value:undefined)
const selectable=computed(()=>props.tab!=='sprites' && props.tab!=='status')
const activeRect=computed(()=>{
  if (props.model.board || !props.active) return undefined
  const data=selectable.value && props.tab==='keys'?targetKey.value?.rect:visibleSprite.value?.dest
  return safeRect(data)?data:undefined
})
const scale=computed(()=>face.value[2]/face.value[3])
const unitsPerPx=computed(()=>face.value[2]/Math.max(1,surfaceWidth.value||300))
const handle=computed(()=>{
  const r=activeRect.value, size=24*unitsPerPx.value, grip=10*unitsPerPx.value
  return r?[r[0]+r[2],r[1]+r[3],size,grip]:undefined
})
const hint=computed(()=>props.tab==='keys'?
  (props.model.board?t('Web.Editor.SelectKey'):t('Web.Editor.DragKey')):
  props.tab==='sprites'?t('Web.Editor.SpriteHint'):
  props.tab==='status'?t('Web.Editor.StatusHint'):t('Web.Editor.SelectKey'))
const previewWidth=computed(()=>zoom.value?'min(100%, '+Math.round(810*scale.value)+'px)':
  'min(100%, '+Math.round(560*scale.value)+'px)')
const cropSafe=(r:Rect | undefined)=>safeRect(r) && r[2]*r[3]<=16*1024*1024
function render() {
  const img=photo.value, g=graphic.value
  if (!img?.complete || !img.naturalWidth || !g || !cropSafe(g.source) || !validSize(g.dest)) return
  if (canvas.value) drawFace(canvas.value,img,g.source,g.dest)
  if (overlays.value) {
    const context=overlays.value.getContext('2d')
    context?.clearRect(0,0,overlays.value.width,overlays.value.height)
    const s=visibleSprite.value
    if (s && !s.shape && cropSafe(s.source)) {
      const m={ icons:[[s.source,s.dest,'',s.name]] as [[Rect,Rect,string,string]], ink:props.model.general.ink }
      drawSprites(overlays.value,m,{icons:Uint8Array.of(255)},prepareSprites(img,m))
    }
  }
}
watch(url,()=>{failed.value=false})
watch([graphic,vectorPanel,visibleSprite,()=>props.model.general.ink],()=>nextTick(render),{deep:true,flush:'post'})
function imageReady() {failed.value=false;render()}

type Drag = {pointer:number, start:DOMPoint, rect:Rect, index:number, resize:boolean, kind:'key'|'sprite'}
let drag:Drag|undefined
function point(e:PointerEvent) {
  const transform=layer.value?.getScreenCTM()
  return transform ? new DOMPoint(e.clientX,e.clientY).matrixTransform(transform.inverse()) : undefined
}
function begin(e:PointerEvent,index:number,resize=false,kind:'key'|'sprite'='key') {
  if (!props.active || e.button!==0) return
  if (kind==='key') emit('select',index)
  if (props.model.board) return
  const r=kind==='key'?props.model.keys[index]?.rect:visibleSprite.value?.dest, start=point(e)
  if (!safeRect(r)||!start) return
  e.preventDefault()
  drag={pointer:e.pointerId,start,rect:[...r],index,resize,kind}
  layer.value?.setPointerCapture(e.pointerId)
}
function move(e:PointerEvent) {
  if (!props.active || !drag || drag.pointer!==e.pointerId) return
  const next=point(e)
  if (!next) return
  const dx=Math.round(next.x-drag.start.x), dy=Math.round(next.y-drag.start.y)
  const [x,y,w,h]=drag.rect
  const r:Rect=drag.resize?[x,y,Math.max(1,w+dx),Math.max(1,h+dy)]:[x+dx,y+dy,w,h]
  if (drag.kind==='key') emit('moveKey',drag.index,r)
  else emit('moveSprite',r)
}
function done(e:PointerEvent) { if (drag?.pointer===e.pointerId) drag=undefined }
function selectKey(event:KeyboardEvent,i:number) {
  if (event.key==='Enter' || event.key===' ') { event.preventDefault();emit('select',i) }
}
</script>

<template>
  <section class="editor-preview" aria-labelledby="editor-preview-heading" :class="{'is-zoomed':zoom,'in-general':tab==='general'}">
    <div class="preview-title">
      <h2 id="editor-preview-heading">{{ t('Web.Editor.Preview') }}</h2>
      <button v-if="tab!=='general'" type="button" class="tool-action zoom" @click="zoom=!zoom" :aria-pressed="zoom">
        {{ t(zoom?'Web.Editor.Fit':'Web.Editor.Zoom') }}
      </button>
    </div>
    <div class="preview-window">
      <p v-if="failed || sourceFailed" class="preview-error" role="status">{{ t('Web.Editor.PanelError') }}</p>
      <div v-else ref="surface" class="preview-machine" :style="{width:previewWidth,aspectRatio:scale}">
        <img ref="photo" :src="url || undefined" :alt="vectorPanel?model.general.name:''" :class="{invisible:!vectorPanel}" draggable="false"
          @load="imageReady" @error="failed=true">
        <canvas v-if="!vectorPanel" ref="canvas" :width="face[2]" :height="face[3]" :aria-label="model.general.name"/>
        <canvas v-if="!model.board" ref="overlays" :width="face[2]" :height="face[3]" aria-hidden="true"/>
        <img v-if="visibleSprite?.shape" class="status-overlay" :src="statusImage(visibleSprite.shape)" :style="position(visibleSprite.dest,face)" alt="">
        <svg v-if="tab!=='status'" ref="layer" class="editor-hotspots" :viewBox="face.join(' ')" preserveAspectRatio="none"
          @pointermove="move" @pointerup="done" @pointercancel="done" @lostpointercapture="done">
          <defs v-if="defs" v-html="defs"/>
          <template v-if="selectable">
            <g v-for="{key,i,shape} in keys" :key="i" class="editor-key" :class="{movable:!model.board&&tab==='keys'}"
              :data-key-index="i" role="button" :tabindex="i===selectedKey || (i===0&&selectedKey<0)?0:-1"
              :aria-label="(key.keyname?key.keyname+' · ':'')+kikoHex(key.kiko)" :aria-pressed="i===selectedKey && tab==='keys'"
              @click="emit('select',i)" @keydown="selectKey($event,i)"
              @pointerdown="model.board || tab==='general' ? undefined : begin($event,i)">
              <g v-if="shape" v-html="shape"/>
              <rect v-else :x="key.rect[0]" :y="key.rect[1]" :width="key.rect[2]" :height="key.rect[3]"/>
            </g>
            <g v-if="tab==='keys'&&keyShape" class="key-highlight" v-html="keyShape" aria-hidden="true"/>
          </template>
          <rect v-if="activeRect" class="selection" :class="{movable:!!visibleSprite}" :x="activeRect[0]" :y="activeRect[1]"
            :width="activeRect[2]" :height="activeRect[3]" vector-effect="non-scaling-stroke"
            @pointerdown="visibleSprite&&begin($event,-1,false,'sprite')"/>
          <g v-if="handle" aria-hidden="true">
            <rect class="resize-handle" :x="handle[0]-handle[2]/2" :y="handle[1]-handle[2]/2" :width="handle[2]" :height="handle[2]"
              @pointerdown.stop="begin($event,selectedKey,true,visibleSprite?'sprite':'key')"/>
            <rect class="resize-grip" :x="handle[0]-handle[3]/2" :y="handle[1]-handle[3]/2" :width="handle[3]" :height="handle[3]"
              vector-effect="non-scaling-stroke"/>
          </g>
        </svg>
      </div>
    </div>
    <p class="preview-hint">{{ hint }}</p>
  </section>
</template>

<style scoped>
.editor-preview { background:var(--surface); border:1px solid var(--line); border-radius:6px; min-width:0; overflow:hidden; }
.preview-title { display:flex; justify-content:space-between; align-items:center; gap:8px; min-height:56px; padding:9px 15px; border-bottom:1px solid var(--control); }
.preview-title h2 { font-size:14px; margin:0; }
.preview-title .zoom { min-height:32px; padding:4px 9px; }
.preview-window { background:var(--subtle); display:grid; justify-items:center; align-items:center; padding:14px; min-height:130px; max-height:max(270px,calc(100dvh - 248px)); overflow:auto; }
.preview-machine { position:relative; isolation:isolate; overflow:hidden; max-width:100%; flex-shrink:0; align-self:start; }
.preview-machine>* { position:absolute; inset:0; width:100%; height:100%; pointer-events:none; }
.preview-machine img { object-fit:fill; }
.preview-machine .status-overlay { right:auto; bottom:auto; }
.invisible { opacity:0; }
.editor-hotspots { overflow:visible; }
.editor-key { fill:transparent; stroke:none; pointer-events:all; cursor:pointer; }
.editor-key:hover,.editor-key:focus-visible { fill:#16b7a13a; stroke:#146e60; stroke-width:3; outline:none; }
.key-highlight { fill:#0eae9063; stroke:#fff; stroke-width:3; pointer-events:none; }
.selection { fill:#0eae9037; stroke:#00725f; stroke-width:2; pointer-events:none; }
.selection.movable { fill:#0eae9037; pointer-events:all; }
.movable { cursor:grab; touch-action:none; }
.movable:active { cursor:grabbing; }
.resize-handle { fill:transparent; pointer-events:all; cursor:nwse-resize; touch-action:none; }
.resize-grip { fill:#00725f; stroke:white; stroke-width:1.5; pointer-events:none; }
.preview-hint,.preview-error { margin:0; padding:12px 15px; color:var(--muted); font-size:13px; }
.preview-error { color:var(--danger); }
@media(max-width:740px){
  .editor-preview { display:grid; grid-template-columns:1fr; }
  .preview-title { min-height:44px; padding:5px 10px; }
  .preview-window { max-height:340px; min-height:0; padding:10px; }
  .preview-machine { width:min(100%,175px) !important; }
  .is-zoomed .preview-machine { width:min(100%,280px) !important; }
  .preview-hint { padding:8px 10px; }
  .editor-preview.in-general { grid-template-columns:76px 1fr; grid-template-rows:1fr auto; padding:9px; }
  .in-general .preview-title { grid-column:2; grid-row:1; border:0; align-items:end; }
  .in-general .preview-window { grid-column:1; grid-row:1 / 3; padding:4px; max-height:116px; align-items:start; }
  .in-general .preview-machine { width:min(100%,58px) !important; }
  .in-general .preview-hint { grid-column:2; grid-row:2; }
}
</style>
