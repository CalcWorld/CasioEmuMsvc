import { download } from '../../renderer/capture'
import { computed, onBeforeUnmount, ref } from 'vue'
import { ApiError, importModel, exportModel, pickNativePackage, discardNativePackage, saveNativePackage, type Entry, type PackageSelection } from '../../sdk'
import { t } from '../i18n'
import { packageNeedsPassword } from '../../sdk/packageHeader'

// The import bar and export dialog stay in their original layout positions.
export function usePackageManagement(refresh:()=>Promise<void>,notify:(key:string,success?:boolean)=>void,nativeFiles:()=>boolean=()=>false) {
  const pendingPackage = ref<PackageSelection>(), password = ref('')
  const nativePicker=computed(nativeFiles)
  const lifetime=new AbortController()
  let disposed=false
  const managementStatus = ref(''), managementBusy = ref(false)
  async function choosePackage(event: Event) {
    const input = event.target as HTMLInputElement
    const file = input.files?.[0]
    input.value = ''
    if (!file || managementBusy.value) return
    cancelPackage()
    managementBusy.value=true
    try{
      if(await packageNeedsPassword(file)){
        if(disposed)return
        pendingPackage.value=file
        managementStatus.value=t('Web.PasswordRequired')
        return
      }
    }finally{managementBusy.value=false}
    if(!disposed)void importPackage(file)
  }
  async function chooseNativePackage() {
    if(managementBusy.value||disposed||!nativePicker.value)return
    managementBusy.value=true
    let source:Awaited<ReturnType<typeof pickNativePackage>>
    try {
      source=await pickNativePackage(lifetime.signal)
      if(!source)return // The OS picker was cancelled; keep a previous selection.
      if(disposed){void discardNativePackage(source).catch(()=>{});return}
      cancelPackage()
      if(source.encrypted){
        pendingPackage.value=source
        managementStatus.value=t('Web.PasswordRequired')
        return
      }
    }catch(err){
      if(disposed)return
      cancelPackage()
      notify(err instanceof ApiError?'Web.ImportUnchanged':'Web.ImportFailed')
      return
    }finally{managementBusy.value=false}
    if(source&&!disposed)void importPackage(source)
  }
  function cancelPackage() {
    if(pendingPackage.value)void discardNativePackage(pendingPackage.value).catch(()=>{})
    pendingPackage.value = undefined
    password.value = ''
    managementStatus.value = ''
  }
  async function importPackage(file: PackageSelection) {
    if (managementBusy.value||disposed) return
    managementBusy.value = true
    managementStatus.value = ''
    try {
      await importModel(file,password.value,lifetime.signal)
      if(disposed){void discardNativePackage(file).catch(()=>{});return}
      cancelPackage()
      notify('Web.ImportComplete',true)
      await refresh()
    } catch (err) {
      if(disposed){void discardNativePackage(file).catch(()=>{});return}
      const code=err instanceof ApiError?err.code:''
      if (code==='password-required'||code==='password-invalid') {
        pendingPackage.value=file
        managementStatus.value=t(code==='password-required'?'Web.PasswordRequired':'Web.PackagePasswordInvalid')
      } else {
        void discardNativePackage(file).catch(()=>{})
        cancelPackage()
        notify(code==='model-storage-unavailable'?'Web.ModelStorageUnavailable':code?'Web.ImportUnchanged':'Web.ImportFailed')
      }
    }
    finally { password.value=''; managementBusy.value=false }
  }
  const exportDialog = ref<HTMLDialogElement>()
  const exportTarget = ref<Pick<Entry,'id'|'folder'>>()
  const exportPassword = ref('')
  const exporting = ref(false)
  function openExport(model: Pick<Entry,'id'|'folder'>) {
    exportTarget.value = model
    exportPassword.value = ''
    managementStatus.value = ''
    exportDialog.value?.showModal()
  }
  async function exportPackage() {
    const m = exportTarget.value
    if (!m || exporting.value) return
    exporting.value = true
    try {
      if(nativePicker.value)await saveNativePackage(m.id,m.folder+'.package',exportPassword.value,lifetime.signal)
      else await download(await exportModel(m.id,exportPassword.value),m.folder+'.package')
    } catch (err) {
      if(!disposed)notify(err instanceof ApiError && err.code==='nonportable-path'?'Web.ExportNonportablePath':'Web.ExportFailed')
    }
    finally {
      exporting.value = false
      exportDialog.value?.close()
    }
  }
  function clearExport() {
    exportPassword.value=''
    exportTarget.value=undefined
  }

  onBeforeUnmount(()=>{disposed=true;lifetime.abort();cancelPackage()})
  return {pendingPackage,password,managementStatus,managementBusy,nativePicker,chooseNativePackage,choosePackage,cancelPackage,importPackage,
    exportDialog,exportTarget,exportPassword,exporting,openExport,exportPackage,clearExport}
}
