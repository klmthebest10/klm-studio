// jembatan halaman "Alamat & Sambungan" → proses utama (sambung otomatis vMix / OBS)
const { contextBridge, ipcRenderer } = require('electron');
contextBridge.exposeInMainWorld('klm', {
  check: (o) => ipcRenderer.invoke('klm:check', o || {}),
  addVmix: (url, title) => ipcRenderer.invoke('klm:addVmix', url, title),
  addObs: (url, name, pass) => ipcRenderer.invoke('klm:addObs', url, name, pass),
  getObsPass: () => ipcRenderer.invoke('klm:getObsPass'),
});
