// Whether someone is looking at the window. Notifications only go out when
// nobody is: the window lost focus, is hidden, or was closed into the
// background (which the main process reports, as page visibility alone does
// not say so everywhere).

let focused = typeof document !== 'undefined' ? document.hasFocus() : true;
let shown = true;
let watching = false;

export function watchAttention(): void {
  if (watching) return;
  watching = true;
  window.addEventListener('focus', () => {
    focused = true;
  });
  window.addEventListener('blur', () => {
    focused = false;
  });
  window.desk.onWindowShown((value) => {
    shown = value;
  });
}

export function attentive(): boolean {
  return shown && focused && document.visibilityState === 'visible';
}
