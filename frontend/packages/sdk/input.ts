import type { Button } from './index'

const keysByCode:Record<string,string> = {
  Enter:'Return', Escape:'Escape', Space:'Space', PageUp:'PageUp', PageDown:'PageDown',
  ArrowLeft:'Left', ArrowRight:'Right', ArrowUp:'Up', ArrowDown:'Down',
  ShiftLeft:'Left Shift', ShiftRight:'Right Shift', ControlLeft:'Left Ctrl', ControlRight:'Right Ctrl',
  AltLeft:'Left Alt', AltRight:'Right Alt', CapsLock:'CapsLock',
  NumpadAdd:'Keypad +', NumpadSubtract:'Keypad -', NumpadMultiply:'Keypad *', NumpadDivide:'Keypad /',
  NumpadEnter:'Keypad Enter', NumpadDecimal:'Keypad .', NumpadComma:'Keypad ,', NumpadEqual:'Keypad ='
}
function physicalBinding(code:string) {
  return /^Numpad[0-9]$/.test(code)?'Keypad '+code.at(-1):keysByCode[code]
}
export function bindingName(e:KeyboardEvent) {
  if (e.code==='Unidentified' || e.key==='Dead' || e.key==='Process' || e.isComposing) return ''
  return physicalBinding(e.code) ?? e.key
}

export function modifierKey(e:KeyboardEvent) {
  if(e.isComposing || e.metaKey || e.shiftKey || e.getModifierState('AltGraph')) return false
  return /^Control(Left|Right)$/.test(e.code) && e.key==='Control' && !e.altKey ||
    /^Alt(Left|Right)$/.test(e.code) && e.key==='Alt' && !e.ctrlKey
}

// Match SDL key names in model order. Keep explicit bindings ahead of aliases.
const aliases: Record<string, string> = {
  return: 'enter', esc: 'escape', ' ': 'space', 'page up': 'pageup',
  'page down': 'pagedown', 'left ctrl': 'controlleft', 'right ctrl': 'controlright',
  'left shift': 'shiftleft', 'right shift': 'shiftright',
  'left alt': 'altleft', 'right alt': 'altright', 'caps lock': 'capslock'
}
export const normalizeBinding = (s: string) => {
  const key = s.toLowerCase().replace(/^arrow/, '')
  return aliases[key] ?? key
}

export function shortcuts(buttons: Button[]) {
  const keys = new Map<string,number>()
  function bind(s: string, code: number) {
    if (s && !keys.has(s)) keys.set(s, code)
  }
  for (const [code, name] of buttons) bind(normalizeBinding(name), code)
  for (const [code, name] of buttons) {
    const key = normalizeBinding(name)
    if (!key) continue
    if (key.startsWith('keypad ')) bind(normalizeBinding(key.slice(7)), code)
    if (key === 'delete') bind('backspace', code)
    if (key === 'backspace') bind('delete', code)
  }
  if (keys.has('enter')) bind('=', keys.get('enter')!)
  return (key:string, physical:string, physicalOnly=false) => {
    const k=normalizeBinding(key)
    const exact=keys.get(physical.toLowerCase())
    if(physicalOnly) return exact
    const named=physical.startsWith('Numpad')?physicalBinding(physical):undefined
    // Physical keypad names match the editor even when NumLock or the locale
    // changes the logical character. Retain literal-code, legacy locale and
    // unqualified aliases as fallbacks, in that order.
    return (named?keys.get(normalizeBinding(named)):undefined) ?? exact
      ?? (physical.startsWith('Numpad')?keys.get('keypad '+k):undefined) ?? keys.get(k)
  }
}

// Ownership is per input source. Holding a key with the mouse and a keyboard
// must produce exactly one down and one up, in either release order.
export class InputState {
  private sources = new Map<string, number>()
  private send: (code: number, down: boolean) => void
  constructor(send: (code: number, down: boolean) => void) { this.send = send }
  down(source: string, code: number) {
    if (this.sources.has(source)) return
    const held = [...this.sources.values()].includes(code)
    this.sources.set(source, code)
    if (!held) this.send(code, true)
  }
  up(source: string) {
    const code = this.sources.get(source)
    if (code === undefined) return
    this.sources.delete(source)
    if (![...this.sources.values()].includes(code)) this.send(code, false)
  }
  locked(code: number) { return this.sources.has('lock:'+code) }
  toggle(code: number) {
    if (this.locked(code)) this.up('lock:'+code)
    else this.down('lock:'+code, code)
  }
  release(keepLocks = false) {
    for (const id of this.sources.keys())
      if (!keepLocks || !id.startsWith('lock:')) this.up(id)
  }
}
