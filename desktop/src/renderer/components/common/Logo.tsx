import { useId } from 'react';

const BUBBLE =
  'M162 172 H318 A58 58 0 0 1 376 230 V304 A58 58 0 0 1 318 362 H214 C198 382 168 404 120 414 C140 394 150 372 150 360 A58 58 0 0 1 104 304 V230 A58 58 0 0 1 162 172 Z';
const SMALL_BUBBLE =
  'M152 164 H326 A64 64 0 0 1 390 228 V312 A64 64 0 0 1 326 376 H212 C194 398 160 420 104 430 C126 406 136 386 136 374 A64 64 0 0 1 88 312 V228 A64 64 0 0 1 152 164 Z';

/**
 * The DeskCode mark, as in resources/icon.svg: a prompt in a speech bubble,
 * with another AI typing behind it. Up to 28 px it is drawn like
 * resources/icon-small.svg (bolder, without the small details), cropped to
 * the rounded square either way.
 */
export function Logo({ size = 24, className = '' }: { size?: number; className?: string }) {
  // Gradient ids must not clash between logos on the same page.
  const id = useId().replace(/[^a-zA-Z0-9_-]/g, '');
  const small = size <= 28;
  return (
    <svg width={size} height={size} viewBox="32 32 448 448" className={`shrink-0 ${className}`} aria-hidden data-testid="logo">
      <defs>
        <linearGradient id={`${id}bg`} x1="0" y1="0" x2="1" y2="1">
          <stop offset="0" stopColor={small ? '#7d7aff' : '#8582ff'} />
          {!small && <stop offset="0.55" stopColor="#5a55e6" />}
          <stop offset="1" stopColor="#3731b8" />
        </linearGradient>
        <radialGradient id={`${id}glow`} cx="0.22" cy="0.16" r="0.75">
          <stop offset="0" stopColor="#ffffff" stopOpacity="0.3" />
          <stop offset="0.6" stopColor="#ffffff" stopOpacity="0" />
        </radialGradient>
        <linearGradient id={`${id}ink`} x1="0" y1="0" x2="1" y2="1">
          <stop offset="0" stopColor="#5e5af0" />
          <stop offset="1" stopColor="#352fb2" />
        </linearGradient>
        <filter id={`${id}lift`} x="-20%" y="-20%" width="140%" height="150%">
          <feGaussianBlur in="SourceAlpha" stdDeviation="12" />
          <feOffset dy="12" result="blur" />
          <feFlood floodColor="#1c1880" floodOpacity="0.35" />
          <feComposite in2="blur" operator="in" result="shadow" />
          <feMerge>
            <feMergeNode in="shadow" />
            <feMergeNode in="SourceGraphic" />
          </feMerge>
        </filter>
      </defs>
      <rect x="32" y="32" width="448" height="448" rx="108" fill={`url(#${id}bg)`} />
      {small ? (
        <>
          <rect x="216" y="84" width="212" height="176" rx="60" fill="#ffffff" fillOpacity="0.42" />
          <path d={SMALL_BUBBLE} fill="#ffffff" />
          <path d="M152 226 L212 270 L152 314" fill="none" stroke="#3f3ac6" strokeWidth="44" strokeLinecap="round" strokeLinejoin="round" />
          <rect x="236" y="288" width="96" height="42" rx="21" fill="#3f3ac6" />
        </>
      ) : (
        <>
          <rect x="32" y="32" width="448" height="448" rx="108" fill={`url(#${id}glow)`} />
          <rect x="198" y="92" width="218" height="164" rx="56" fill="#ffffff" fillOpacity="0.4" />
          {[266, 306, 346].map((cx) => (
            <circle key={cx} cx={cx} cy="132" r="12" fill="#2d2799" fillOpacity="0.45" />
          ))}
          <g filter={`url(#${id}lift)`}>
            <path d={BUBBLE} fill="#ffffff" />
          </g>
          <path d="M166 232 L216 268 L166 304" fill="none" stroke={`url(#${id}ink)`} strokeWidth="30" strokeLinecap="round" strokeLinejoin="round" />
          <rect x="238" y="288" width="82" height="30" rx="15" fill={`url(#${id}ink)`} />
        </>
      )}
    </svg>
  );
}
