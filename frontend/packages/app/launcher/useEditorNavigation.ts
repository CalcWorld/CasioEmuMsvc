import { localBackend } from '../../sdk/transport'
import { pageParams, pageUrl } from '../navigation'
import { nextTick, onMounted, onUnmounted, ref } from 'vue'
import { t } from '../i18n'

export function useEditorNavigation(isDirty:()=>boolean|undefined) {
  // Keep this launcher mounted so editor navigation does not reset its filters,
  // scroll, focus or local instance windows.
  function editParam() {
    const id=pageParams().get('edit')
    return id && (localBackend?/^\d+-\d+$/:/^[0-9]{1,20}$/).test(id)?id:null
  }
  const editing=ref(editParam())
  let editorScroll=0, editorTrigger:HTMLElement|undefined, skipLeaveConfirmation=false
  function editorUrl(id:string|null) {
    const params=pageParams()
    if (id) params.set('edit',id)
    else params.delete('edit')
    return pageUrl(location.pathname,params)
  }
  function showEditor(id:string,trigger:HTMLElement) {
    editorScroll=window.scrollY
    editorTrigger=trigger
    history.pushState({casioLocalEditor:true,editorScroll},'',editorUrl(id))
    editing.value=id
    void nextTick(()=>window.scrollTo(0,0))
  }
  function setEditor(id:string|null) {
    editing.value=id
    void nextTick(()=>{
      if (id) window.scrollTo(0,0)
      else {
        window.scrollTo(0,editorScroll)
        if (editorTrigger?.isConnected) editorTrigger.focus({preventScroll:true})
      }
    })
  }
  function editorNavigation() {
    const next=editParam()
    if (next===editing.value) return
    if (!skipLeaveConfirmation && editing.value && isDirty()
        && !window.confirm(t('Web.Editor.DiscardHint'))) {
      history.pushState({casioLocalEditor:true,editorScroll},'',editorUrl(editing.value))
      return
    }
    skipLeaveConfirmation=false
    if (next) editorScroll=history.state?.editorScroll??window.scrollY
    setEditor(next)
  }
  function replaceEditor(id:string|null) {
    history.replaceState(history.state,'',editorUrl(id))
    setEditor(id)
  }
  function closeEditor() {
    if (history.state?.casioLocalEditor) {
      skipLeaveConfirmation=true
      history.back()
    } else replaceEditor(null)
  }
  onMounted(()=>window.addEventListener('popstate',editorNavigation))
  onUnmounted(()=>window.removeEventListener('popstate',editorNavigation))
  return {editing,showEditor,closeEditor,replaceEditor}
}
