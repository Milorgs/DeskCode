// Small DOM checks shared by keyboard handlers.

/** A dialog or the command palette is open; window shortcuts stay quiet. */
export function modalOpen(): boolean {
  return document.querySelector('[aria-modal="true"]') !== null;
}

/** A text field (or the terminal's hidden one) has the keyboard. */
export function editableFocused(): boolean {
  const element = document.activeElement as HTMLElement | null;
  if (!element) return false;
  return element.tagName === 'TEXTAREA' || element.tagName === 'INPUT' || element.tagName === 'SELECT' || element.isContentEditable;
}

/** Whether a DOM node is inside a terminal screen. */
export function inTerminal(node: EventTarget | null): boolean {
  return node instanceof Element && !!node.closest('.terminal-screen');
}
