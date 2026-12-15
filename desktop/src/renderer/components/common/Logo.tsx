import { useId } from 'react';

/**
 * The DeskCode mark, as in resources/icon.svg: two voices that meet in one
 * point, and together are the prompt. Up to 28 px the strokes are bolder, as
 * in resources/icon-small.svg.
 */
export function Logo({ size = 24, className = '' }: { size?: number; className?: string }) {
  // Gradient ids must not clash between logos on the same page.
  const id = useId().replace(/[^a-zA-Z0-9_-]/g, '');
  const stroke = size <= 28 ? 72 : 60;
  return (
    <svg width={size} height={size} viewBox="32 32 448 448" className={`shrink-0 ${className}`} aria-hidden data-testid="logo">
      <defs>
        <linearGradient id={`${id}ink`} x1="0" y1="0" x2="0.35" y2="1">
          <stop offset="0" stopColor="#2b2b36" />
          <stop offset="1" stopColor="#121217" />
        </linearGradient>
        {/* In user space, so a line as thin as its path still gets its gradient. */}
        <linearGradient id={`${id}first`} gradientUnits="userSpaceOnUse" x1="192" y1="142" x2="328" y2="256">
          <stop offset="0" stopColor="#ffffff" />
          <stop offset="1" stopColor="#dcdcf4" />
        </linearGradient>
        <linearGradient id={`${id}second`} gradientUnits="userSpaceOnUse" x1="192" y1="370" x2="328" y2="256">
          <stop offset="0" stopColor="#6f66ff" />
          <stop offset="1" stopColor="#a7a2ff" />
        </linearGradient>
      </defs>
      <rect x="32" y="32" width="448" height="448" rx="104" fill={`url(#${id}ink)`} />
      <rect x="34" y="34" width="444" height="444" rx="102" fill="none" stroke="#ffffff" strokeOpacity="0.12" strokeWidth="4" />
      <path d="M192 142 L328 256" stroke={`url(#${id}first)`} strokeWidth={stroke} strokeLinecap="round" />
      <path d="M192 370 L328 256" stroke={`url(#${id}second)`} strokeWidth={stroke} strokeLinecap="round" />
    </svg>
  );
}
