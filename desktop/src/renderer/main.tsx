import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import { App } from './App';
import { isMac, isWindows } from './lib/platform';
import { init } from './state/store';
import './styles/index.css';

document.documentElement.dataset.platform = isMac ? 'mac' : isWindows ? 'windows' : 'linux';
createRoot(document.getElementById('root') as HTMLElement).render(
  <StrictMode>
    <App />
  </StrictMode>,
);
void init();
