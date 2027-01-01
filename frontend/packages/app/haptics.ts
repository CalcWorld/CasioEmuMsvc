import {nativeBridge} from '../sdk/transport'
import {keyVibration} from './preferences'

const host=nativeBridge()
export const supportsVibration=!!host?.mobile || typeof navigator.vibrate==='function'

export function vibrateKey(){
  if(!supportsVibration || !keyVibration.value)return
  try{
    if(host?.mobile)host.send('key-vibration')
    else navigator.vibrate(100)
  }catch{ /* Haptics are optional and must never block key input. */ }
}

// Touch pointerdown can precede the browser's first user activation.
export function pointerFeedback(event:PointerEvent){
  if(!host?.mobile && event.pointerType!=='mouse' && navigator.userActivation?.hasBeenActive===false){
    const target=event.currentTarget
    const click=(e:MouseEvent)=>{
      clearTimeout(timeout)
      if(e.composedPath().includes(target!))vibrateKey()
    }
    const timeout=setTimeout(()=>window.removeEventListener('click',click,true),1000)
    window.addEventListener('click',click,{once:true,capture:true})
  }else vibrateKey()
}
