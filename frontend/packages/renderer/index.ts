import type { Frame, Model, Rect } from '../sdk'

export function position([x,y,w,h]: Rect, [, ,width,height]: Rect) {
  return { left: x/width*100+'%', top:y/height*100+'%', width:w/width*100+'%', height:h/height*100+'%' }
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

export function drawLcd(canvas: HTMLCanvasElement, m: Model, frame: Frame) {
  const ctx = canvas.getContext('2d')!
  const [r,g,b] = m.ink
  const dx = m.board ? 1 : m.pitch[2] || m.pixel[2]
  const dy = m.board ? 1 : m.pitch[3] || m.pixel[3]
  const w = m.board ? 1 : m.pixel[2], h = m.board ? 1 : m.pixel[3]
  ctx.clearRect(0,0,canvas.width,canvas.height)
  ctx.fillStyle = 'rgb('+[r,g,b].join(',')+')'
  for (let i=0; i<frame.pixels.length; i++) {
    if (!frame.pixels[i]) continue
    ctx.globalAlpha = frame.pixels[i]/255
    ctx.fillRect(i%m.width*dx,Math.floor(i/m.width)*dy,w,h)
  }
  ctx.globalAlpha = 1
}

export function panelBackground(panel: HTMLImageElement, m: Model) {
  const sample = document.createElement('canvas')
  // The SVG viewport belongs to the face, not the LCD. A viewBox-only
  // image can otherwise be letterboxed before its top-left pixel is read.
  const [, , width, height] = m.source
  sample.width = m.board ? width : 1
  sample.height = m.board ? height : 1
  const ctx = sample.getContext('2d')!
  if (m.board) ctx.drawImage(panel,0,0,width,height)
  else ctx.drawImage(panel,-m.source[0],-m.source[1])
  const [r,g,b,a] = ctx.getImageData(0,0,1,1).data
  return a === 255 ? `rgb(${r}, ${g}, ${b})` : '#000'
}

// Older interfaces store white alpha masks alongside the face. Tint only
// these masks, keeping artwork with its own colours intact. Cache per model.
export function prepareSprites(panel: HTMLImageElement, m: Model) {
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

export function drawSprites(canvas: HTMLCanvasElement, m: Model, f: Frame, prepared: ReturnType<typeof prepareSprites>) {
  const ctx = canvas.getContext('2d')!
  ctx.clearRect(0,0,canvas.width,canvas.height)
  prepared.forEach((sprite,i) => {
    if (!sprite || !f.icons[i]) return
    ctx.globalAlpha = f.icons[i]/255
    ctx.drawImage(sprite,...m.icons[i]![1])
  })
  ctx.globalAlpha = 1
}
