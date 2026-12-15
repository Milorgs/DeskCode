// What the window's own system expects: keys and where its buttons sit.

const platform = typeof navigator === 'undefined' ? '' : navigator.platform;

export const isMac = /^mac/i.test(platform);
export const isWindows = /^win/i.test(platform);
