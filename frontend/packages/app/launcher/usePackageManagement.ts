import { download } from '../../renderer/capture'
import { ref } from 'vue'
import { ApiError, importModel, exportModel, type Entry } from '../../sdk'
import { t } from '../i18n'
import { packageNeedsPassword } from '../../sdk/packageHeader'

// The import bar and export dialog stay in their original layout positions.
export function usePackageManagement(refresh:()=>Promise<void>,notify:(key:string,success?:boolean)=>void) {
  const pendingPackage = ref<File>(), password = ref('')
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
        pendingPackage.value=file
        managementStatus.value=t('Web.PasswordRequired')
        return
      }
    }finally{managementBusy.value=false}
    void importPackage(file)
  }
  function cancelPackage() {
    pendingPackage.value = undefined
    password.value = ''
    managementStatus.value = ''
  }
  async function importPackage(file: File) {
    if (managementBusy.value) return
    managementBusy.value = true
    managementStatus.value = ''
    try {
      await importModel(file,password.value)
      cancelPackage()
      notify('Web.ImportComplete',true)
      await refresh()
    } catch (err) {
      const code=err instanceof ApiError?err.code:''
      if (code==='password-required'||code==='password-invalid') {
        pendingPackage.value=file
        managementStatus.value=t(code==='password-required'?'Web.PasswordRequired':'Web.PackagePasswordInvalid')
      } else {
        cancelPackage()
        notify(code?'Web.ImportUnchanged':'Web.ImportFailed')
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
      await download(await exportModel(m.id,exportPassword.value),m.folder+'.package')
    } catch (err) {
      notify(err instanceof ApiError && err.code==='nonportable-path'?'Web.ExportNonportablePath':'Web.ExportFailed')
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

  return {pendingPackage,password,managementStatus,managementBusy,choosePackage,cancelPackage,importPackage,
    exportDialog,exportTarget,exportPassword,exporting,openExport,exportPackage,clearExport}
}
