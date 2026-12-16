// Who takes part when several AIs discuss. There is one list of people: the
// conversation's members, or those chosen for one that has not started yet.
// The members panel and the composer both show it; the user picks everyone.
import type { SavedMember } from '../../shared/ipc';
import { MAIN_SEAT, type MemberPermission, type Provider, type SessionMember } from '../../shared/protocol';
import type { Translate } from '../i18n';

export interface Seat {
  /** A member's id, or MAIN_SEAT for DeskCode. */
  id: string;
  name: string;
  profile: string;
  /** Takes part in the discussion about to start. */
  on: boolean;
}

/** Someone who can be asked to take part. */
export interface Candidate {
  name: string;
  profile: string;
  on: boolean;
  /** How to bring in someone who is not in the conversation yet. */
  invite?: Pick<SavedMember, 'name' | 'profile' | 'persona' | 'permission'>;
}

export const SEAT_LIMIT = 8;
export const ROLES: { id: 'architect' | 'product' | 'tester'; permission: MemberPermission }[] = [
  { id: 'architect', permission: 'read' },
  { id: 'product', permission: 'read' },
  { id: 'tester', permission: 'read' },
];

const same = (a: string, b: string) => a.toLowerCase() === b.toLowerCase();

/** Members chosen for a conversation that has not started, in the shape of those in one that has. */
export function draftMembers(members: readonly SavedMember[]): SessionMember[] {
  return members.map(({ auto: _auto, ...member }) => ({ ...member, id: `new:${member.name}` }));
}

export function seatsOf(members: readonly SessionMember[], mainProfile: string, out: readonly string[]): Seat[] {
  const on = (name: string) => !out.some((item) => same(item, name));
  return [
    { id: MAIN_SEAT, name: 'DeskCode', profile: mainProfile, on: on('DeskCode') },
    ...members.map((member) => ({ id: member.id, name: member.name, profile: member.profile, on: on(member.name) })),
  ];
}

/** The model for the next one to join: the one the fewest use, DeskCode's last. Different models see different things. */
export function nextProfile(seats: readonly Pick<Seat, 'profile'>[], providers: readonly Pick<Provider, 'name' | 'model'>[], main: string): string {
  if (providers.length === 0) return main;
  const uses = (name: string) => seats.filter((seat) => seat.profile === name).length + (name === main ? 0.5 : 0);
  return [...providers].sort((a, b) => uses(a.name) - uses(b.name))[0].name;
}

/** Everyone to choose from. The order stays the same while people are picked. */
export function candidatesOf(seats: readonly Seat[], saved: readonly SavedMember[], providers: readonly Pick<Provider, 'name' | 'model'>[], t: Translate): Candidate[] {
  const main = seats.find((seat) => seat.id === MAIN_SEAT)?.profile ?? '';
  const next = nextProfile(seats, providers, main);
  const roles = ROLES.map((role) => ({ name: t(`members.role.${role.id}`), persona: t(`members.role.${role.id}.persona`), permission: role.permission, profile: next }));
  const usable = saved.filter((member) => providers.some((provider) => provider.name === member.profile) || seats.some((seat) => same(seat.name, member.name)));
  const ready = [...usable, ...roles.filter((role) => !usable.some((member) => same(member.name, role.name)))];
  const seated = (name: string) => seats.find((seat) => same(seat.name, name));
  return [
    ...seats.filter((seat) => !ready.some((item) => same(item.name, seat.name))).map(({ name, profile, on }) => ({ name, profile, on })),
    ...ready.map(({ name, profile, persona, permission }) => {
      const seat = seated(name);
      return seat ? { name: seat.name, profile: seat.profile, on: seat.on } : { name, profile, on: false, invite: { name, profile, persona, permission } };
    }),
  ];
}
