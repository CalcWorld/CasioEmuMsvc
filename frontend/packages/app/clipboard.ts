// Some WebKit schemes and HTTP headless sessions lack the async API.
// Supply text on the copy event without changing selection or moving focus.
export async function copyText(text:string){
  if(navigator.clipboard?.writeText)return navigator.clipboard.writeText(text)
  let copied=false
  function copy(event:ClipboardEvent){
    if(!event.clipboardData)return
    event.clipboardData.setData('text/plain',text)
    event.preventDefault()
    copied=true
  }
  document.addEventListener('copy',copy,true)
  try{
    if(!document.execCommand('copy') || !copied)throw new Error('Copy unavailable')
  }finally{document.removeEventListener('copy',copy,true)}
}
