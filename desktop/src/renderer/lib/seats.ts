// Who sits at the table when several AIs discuss. People already in the
// conversation come first; with fewer than two, ready-made roles fill up,
// on other models than DeskCode's where there are any: different models see
// different things.
import type { SavedMember } from '../../shared/ipc';
import { MAIN_SEAT, type MemberPermission, type Provider, type SessionMember } from '../../shared/protocol';
import type { Translate } from '../i18n';

export interface Seat {
  /** A member's id, MAIN_SEAT for DeskCode, or 'new:<name>' for someone not invited yet. */
  id: string;
  name: string;
  profile: string;
  persona: string;
  permission: MemberPermission;
  on: boolean;
}

export const SEAT_LIMIT = 8;
export const ROLES: { id: 'architect' | 'reviewer' | 'tester' | 'product'; permission: MemberPermission }[] = [
  { id: 'architect', permission: 'read' },
  { id: 'reviewer', permission: 'read' },
  { id: 'tester', permission: 'read' },
  { id: 'product', permission: 'chat' },
];

export function isNew(seat: Seat): boolean {
  return seat.id.startsWith('new:');
}

export function newSeat(member: Pick<SavedMember, 'name' | 'profile' | 'persona' | 'permission'>): Seat {
  return { id: `new:${member.name}`, name: member.name, profile: member.profile, persona: member.persona, permission: member.permission, on: true };
}

/** The model for the next new seat: the one the fewest at the table use, DeskCode's last. */
export function nextProfile(seats: readonly Pick<Seat, 'profile'>[], providers: readonly Pick<Provider, 'name' | 'model'>[], main: string): string {
  if (providers.length === 0) return main;
  const uses = (name: string) => seats.filter((seat) => seat.profile === name).length + (name === main ? 0.5 : 0);
  return [...providers].sort((a, b) => uses(a.name) - uses(b.name))[0].name;
}

export function proposeSeats(
  members: readonly SessionMember[],
  saved: readonly SavedMember[],
  providers: readonly Pick<Provider, 'name' | 'model'>[],
  mainProfile: string,
  t: Translate,
): Seat[] {
  const seats: Seat[] = [{ id: MAIN_SEAT, name: 'DeskCode', profile: mainProfile, persona: '', permission: 'read', on: true }];
  for (const member of members) seats.push({ id: member.id, name: member.name, profile: member.profile, persona: member.persona, permission: member.permission, on: true });
  const taken = (name: string) => seats.some((seat) => seat.name.toLowerCase() === name.toLowerCase());
  for (const member of saved) {
    if (seats.length >= 3) break;
    if (!taken(member.name) && providers.some((provider) => provider.name === member.profile)) seats.push(newSeat(member));
  }
  for (const role of ROLES) {
    if (seats.length >= 3) break;
    const name = t(`members.role.${role.id}`);
    if (taken(name)) continue;
    seats.push(newSeat({ name, profile: nextProfile(seats, providers, mainProfile), persona: t(`members.role.${role.id}.persona`), permission: role.permission }));
  }
  return seats;
}
