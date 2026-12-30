import '@fontsource/cinzel/latin-500.css';
import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import '@fontsource/kaisei-tokumin/latin-500.css';
import '@fontsource/kaisei-tokumin/latin-700.css';
import '@fontsource/kaisei-tokumin/latin-800.css';
import '@fontsource/zen-kaku-gothic-new/latin-400.css';
import '@fontsource/zen-kaku-gothic-new/latin-500.css';
import '@fontsource/zen-kaku-gothic-new/latin-700.css';
import '@fontsource/jetbrains-mono/latin-500.css';
import '@fontsource/jetbrains-mono/latin-700.css';
import './theme';
import './styles.css';
import App from './App';

// The launcher is an app, not a page: no browser context menu or text selection outside inputs.
window.addEventListener('contextmenu', (e) => {
  if (!(e.target instanceof HTMLInputElement)) e.preventDefault();
});

// Android's app says so before the page starts (LauncherBridge.java); styles.css spares a phone's battery there.
if ((window as { __mhfPlatform?: string }).__mhfPlatform === 'android') document.documentElement.classList.add('android');



createRoot(document.getElementById('root')!).render(
  <StrictMode>
    <App />
  </StrictMode>,
);

import './register.css';
