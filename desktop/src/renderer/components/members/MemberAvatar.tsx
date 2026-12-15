import { initial, memberHue } from '../../lib/members';
import { Logo } from '../common/Logo';

export { memberHue };

/** A round badge with a member's initial in its colour; DeskCode shows the app's mark. */
export function MemberAvatar({ id, name, size = 22, main = false }: { id?: string; name: string; size?: number; main?: boolean }) {
  const style = { width: size, height: size, fontSize: Math.round(size * 0.5) };
  if (main || !id) return <Logo size={size} />;
  return (
    <span
      className="member-avatar inline-flex shrink-0 items-center justify-center rounded-full leading-none font-semibold"
      style={{ ...style, ['--hue' as string]: memberHue(name) }}
      aria-hidden
    >
      {initial(name)}
    </span>
  );
}
