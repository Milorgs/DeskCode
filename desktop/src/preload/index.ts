// Exposes window.desk: one function per allowed method, plus listeners for
// what the main process pushes. Nothing else of Electron or Node reaches the
// page.
import { contextBridge, ipcRenderer, webUtils, type IpcRendererEvent } from 'electron';
import { API_METHODS, IPC_DAEMON, IPC_EVENTS, IPC_FOCUS, IPC_INVOKE, IPC_MENU, IPC_STREAM, IPC_TERMINAL, IPC_UPDATE, IPC_WINDOW } from '../shared/ipc';

const api: Record<string, unknown> = {};
for (const method of API_METHODS) {
  api[method] = (...args: unknown[]) => ipcRenderer.invoke(IPC_INVOKE, method, ...args);
}

function listen(channel: string) {
  return (listener: (payload: unknown) => void) => {
    const handler = (_event: IpcRendererEvent, payload: unknown) => listener(payload);
    ipcRenderer.on(channel, handler);
    return () => {
      ipcRenderer.removeListener(channel, handler);
    };
  };
}

api.onEvents = listen(IPC_EVENTS);
api.onDaemonStatus = listen(IPC_DAEMON);
api.onStreamStatus = listen(IPC_STREAM);
api.onTerminal = listen(IPC_TERMINAL);
api.onFocusSession = listen(IPC_FOCUS);
api.onWindowShown = listen(IPC_WINDOW);
api.onUpdateReady = listen(IPC_UPDATE);
api.onMenu = listen(IPC_MENU);
// Only the preload can tell where a dropped file is.
api.pathOf = (file: File) => {
  try {
    return webUtils.getPathForFile(file);
  } catch {
    return '';
  }
};

contextBridge.exposeInMainWorld('desk', api);
