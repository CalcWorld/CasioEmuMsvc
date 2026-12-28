import type { Frame, Model, Rect } from '../sdk'

// Only actual SVG faces are drawn as a whole vector image. Older hosts
// without panelSvg retain their original v1 presentation behavior.
export function isVectorPanel(panel:Pick<Model,'board'|'panelSvg'>) {
  return panel.panelSvg ?? panel.board
}

export function position([x,y,w,h]: Rect, [, ,width,height]: Rect) {
  return { left: x/width*100+'%', top:y/height*100+'%', width:w/width*100+'%', height:h/height*100+'%' }
}

export function drawFace(canvas:HTMLCanvasElement,panel:HTMLImageElement,source:Rect,face:Rect) {
  const ctx=canvas.getContext('2d')!
  ctx.clearRect(0,0,canvas.width,canvas.height)
  ctx.drawImage(panel,...source,...face)
}

export function displayRect(m: Model): Rect {
  const [x,y,w,h] = m.pixel
  if (m.board) return m.pixel
  return [x,y,(m.width-1)*(m.pitch[2] || w)+w,(m.height-1)*(m.pitch[3] || h)+h]
}

// Only geometric SVG elements and local references are needed for hit testing.
// Never insert arbitrary model XML into the page.
export function geometry(xml: string): string {
  if (!xml) return ''
  const doc = new DOMParser().parseFromString(
    '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink">'+xml+'</svg>', 'image/svg+xml')
  if (doc.querySelector('parsererror')) return ''
  for (const el of doc.querySelectorAll('*')) {
    if (!/^(svg|defs|g|path|polygon|polyline|rect|ellipse|circle|use|symbol)$/.test(el.tagName)) {
      el.remove()
      continue
    }
    for (const attr of [...el.attributes]) {
      if (/^(href|xlink:href)$/.test(attr.name) && /^#[\w.-]+$/.test(attr.value)) continue
      if (!/^(id|viewBox|d|x|y|width|height|points|transform|cx|cy|r|rx|ry|fill-rule)$/.test(attr.name))
        el.removeAttribute(attr.name)
    }
  }
  return doc.documentElement.innerHTML
}

export function statusImage(xml: string) {
  return 'data:image/svg+xml;charset=utf-8,' + encodeURIComponent(
    xml.replace('<svg ', '<svg preserveAspectRatio="none" xmlns:xlink="http://www.w3.org/1999/xlink" '))
}

// The usual integer, non-overlapping LCD grid can be written in one
// operation. Retain the classic rectangle compositor for unusual geometry
// (overlap, fractional/invalid pitch or a very large artwork-sized canvas).
const lcdImages=new WeakMap<HTMLCanvasElement,ImageData>()
function drawLcdPixels(canvas:HTMLCanvasElement,ctx:CanvasRenderingContext2D,m:Model,
  frame:Pick<Frame,'pixels'>,dx:number,dy:number,w:number,h:number):boolean {
  const width=canvas.width,height=canvas.height
  const [r,g,b]=m.ink
  if(!width||!height||width*height>1024*1024 ||
     ![dx,dy,w,h,m.width,m.height].every(n=>Number.isInteger(n)&&n>0) ||
     ![r,g,b].every(n=>Number.isInteger(n)&&n>=0&&n<=255) ||
     w>dx||h>dy||frame.pixels.length!==m.width*m.height ||
     (m.width-1)*dx+w>width || (m.height-1)*dy+h>height)return false
  let image=lcdImages.get(canvas)
  if(!image||image.width!==width||image.height!==height){
    image=ctx.createImageData(width,height)
    lcdImages.set(canvas,image)
  }
  const data=image.data
  data.fill(0) // zero alpha and all pitch gaps
  for(let i=0;i<frame.pixels.length;i++){
    const alpha=frame.pixels[i]
    if(!alpha)continue
    const x=i%m.width*dx,y=Math.floor(i/m.width)*dy
    for(let row=0;row<h;row++){
      let pos=((y+row)*width+x)*4
      for(let col=0;col<w;col++,pos+=4){
        data[pos]=r
        data[pos+1]=g
        data[pos+2]=b
        data[pos+3]=alpha
      }
    }
  }
  ctx.putImageData(image,0,0)
  ctx.globalAlpha=1
  return true
}

export function drawLcd(canvas: HTMLCanvasElement, m: Model, frame: Pick<Frame,'pixels'>) {
  const ctx = canvas.getContext('2d')!
  const [r,g,b] = m.ink
  const dx = m.board ? 1 : m.pitch[2] || m.pixel[2]
  const dy = m.board ? 1 : m.pitch[3] || m.pixel[3]
  const w = m.board ? 1 : m.pixel[2], h = m.board ? 1 : m.pixel[3]
  if(drawLcdPixels(canvas,ctx,m,frame,dx,dy,w,h))return
  ctx.clearRect(0,0,canvas.width,canvas.height)
  ctx.fillStyle = 'rgb('+[r,g,b].join(',')+')'
  for (let i=0; i<frame.pixels.length; i++) {
    if (!frame.pixels[i]) continue
    ctx.globalAlpha = frame.pixels[i]/255
    ctx.fillRect(i%m.width*dx,Math.floor(i/m.width)*dy,w,h)
  }
  ctx.globalAlpha = 1
}

export function panelBackground(panel: HTMLImageElement) {
  const sample = document.createElement('canvas')
  sample.width = 500
  sample.height = 500
  const ctx = sample.getContext('2d')!
  ctx.drawImage(panel,0,0)
  const [r,g,b] = ctx.getImageData(0,0,1,1).data
  return `rgb(${r}, ${g}, ${b})`
}

// Older interfaces store white alpha masks alongside the face. Tint only
// these masks, keeping artwork with its own colours intact. Cache per model.
export function prepareSprites(panel: HTMLImageElement, m: Pick<Model,'icons'|'ink'>) {
  return m.icons.map(icon => {
    if (!icon || icon[2]) return null
    const [,,w,h] = icon[0]
    if (w<=0 || h<=0) return null
    const sprite = document.createElement('canvas')
    sprite.width = w
    sprite.height = h
    const ctx = sprite.getContext('2d')!
    ctx.drawImage(panel,...icon[0],0,0,w,h)
    const pixels = ctx.getImageData(0,0,w,h).data
    for (let i=0; i<pixels.length; i+=4) {
      if (pixels[i+3] && (pixels[i]!==255 || pixels[i+1]!==255 || pixels[i+2]!==255)) return sprite
    }
    ctx.globalCompositeOperation = 'source-in'
    ctx.fillStyle = 'rgb('+m.ink.join(',')+')'
    ctx.fillRect(0,0,w,h)
    return sprite
  })
}

export function drawSprites(canvas: HTMLCanvasElement, m: Pick<Model,'icons'>, f: Pick<Frame,'icons'>, prepared: ReturnType<typeof prepareSprites>) {
  const ctx = canvas.getContext('2d')!
  ctx.clearRect(0,0,canvas.width,canvas.height)
  prepared.forEach((sprite,i) => {
    if (!sprite || !f.icons[i]) return
    ctx.globalAlpha = f.icons[i]/255
    ctx.drawImage(sprite,...m.icons[i]![1])
  })
  ctx.globalAlpha = 1
}
