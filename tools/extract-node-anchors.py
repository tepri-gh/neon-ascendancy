#!/usr/bin/env python3
"""Node anchor candidates for the dynamic garrison, from local research extracts.

Anchors are candidates with a confidence label (vanilla, derived, generated),
not proven placements: the garrison spike and the sweep validate them in game
(docs/design/node-garrison-and-assault.md section 5). Sector AI spots come
from the mine-venues.py index and are typed by their workspot file
(`spot_kind`), and each carries its world path as `spot_ref`. Under L18 a post
is inside the venue when that path is in the venue's own prefab tree; guard
and standing spots are `duty: on`, and seats, lean, bar, drink, smoke, chat
and work spots are `duty: off` (L18.1-3). A node whose tree is too sparse
falls back to the area radius rule and is listed.

Patrol routes follow lead decision L9 (merged into `patrol_splines` with an
`id`, `kind`, `mode` and `confidence`): vanilla worldPatrolSplineNode routes
(data/territory/vanilla_patrols.json) first, then authored routes
(data/territory/patrol_routes.json), then generated nearest-neighbour chains
until the node's route target is met. Vanilla splines are name-filtered to
ground guard walks, count only under the venue's own prefab tree, and each
node keeps at most its route target (L9, A5b, L18.4). Generated routes chain
inside on-duty posts only.

A lore boss's vanilla resting spot becomes the node's boss_seat (L12 item 2):
the entry, phase and workspot NodeRef give the pose, so the mapped
presentation survives after the static cast drops.
"""
import argparse
import json
import math
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CACHE = Path.home() / '.cache/neon-ascendancy/extracts/venues'
OUTPUT = ROOT / 'data/territory/node_anchors.json'
AUTHORED = ROOT / 'data/territory/patrol_routes.json'
VANILLA = ROOT / 'data/territory/vanilla_patrols.json'
OVERRIDES = ROOT / 'data/garrison/node_anchor_overrides.json'
ALIASES = {'loc_q303_paradise': 'loc_q304_combat_tower',
           'loc_sts_wat_kab_07': 'loc_sts_wat_kab_07_casino_bar'}
NODE_ALIASES = {venue: ident for ident, venue in ALIASES.items()}
# Fixed garrison headcounts (owner, 2026-11-29; lead decision L22 / D1).
MINIMUM = {'small': 8, 'medium': 16, 'large': 24, 'very_large': 32}
MAXIMUM = MINIMUM
POST_CAP_FACTOR = 3  # keep at most 3x the size's maximum headcount
# Size table, docs/design/node-garrison-and-assault.md section 1 (L22 / D1).
HEADCOUNT_MID = {'small': 8.0, 'medium': 16.0, 'large': 24.0, 'very_large': 32.0}
PATROL_SHARE = {'small': 0.25, 'medium': 0.30, 'large': 0.35, 'very_large': 0.40}
ROUTE_KINDS = ('approach', 'interior', 'perimeter')
ROUTE_MODES = ('loop', 'pingpong')
# Vanilla spline names are filtered by whole token (L9: only a guard's walk is
# a patrol route). Keep a patrol word or a guard role, drop any exclude word;
# a name with neither is dropped too. Tokenised like tools/garrison-layer.py.
PATROL_WORDS = ('patrol', 'ptrl', 'pat', 'patrole', 'route', 'walk')
GUARD_ROLE_WORDS = ('guard', 'sniper', 'soldier', 'rifleman', 'officer', 'ganger', 'thug', 'enemy')
SPLINE_EXCLUDE_WORDS = (
    'death', 'dead', 'arrival', 'arrive', 'follow', 'escort', 'alerted', 'alert',
    'escape', 'flee', 'run', 'chase', 'car', 'van', 'vehicle', 'drive', 'av',
    'drone', 'fly', 'boat', 'train', 'arena', 'challange', 'challenge',
    'awakening', 'cutscene', 'scene', 'intro', 'outro', 'combat', 'homeless', 'civilian',
)
# A lore boss's resting spot beats a fight arena (L12 item 2). A seat (an
# office, a throne, a chair) beats a bar lean or a lookout. These score
# phase/entry/workspot names, not spline names.
SPOT_SEAT_WORDS = ('sit', 'chair', 'couch', 'throne', 'office', 'bed', 'lie')
SPOT_REST_WORDS = ('bar', 'rest', 'lounge', 'porch', 'lean', 'table', 'drink', 'eat',
                   'sleep', 'relax')
SPOT_COMBAT_WORDS = ('bossfight', 'arena', 'ambush', 'stealth', 'hostile', 'combat',
                     'fight', 'battle', 'attack', 'cover', 'aim')
# Workspot file words -> spot_kind, first match wins. Words are matched as
# substrings except the short ambiguous ones, which must be whole tokens so
# "barbell", "clean" and "parasite" are not read as bar, lean and sit.
SPOT_KINDS = (
    ('civilian', ('dance', 'eat', 'lying', 'sleep', 'beg', 'pray', 'crowd', 'shower', 'toilet', 'sex', 'stripper', 'kid', 'child')),
    ('sit', ('sit', 'bench', 'stool', 'couch', 'chair', 'sofa', 'squat')),
    ('guard', ('guard', 'patrol', 'lookout', 'aim', 'sentry', 'security', 'rifle', 'gun', 'bouncer', 'watch')),
    ('work', ('tablet', 'welder', 'weld', 'terminal', 'computer', 'inspect', 'repair', 'laptop', 'keyboard', 'desk', 'scan', 'mechanic', 'crate', 'box')),
    ('smoke', ('smoke', 'cigarette', 'cig', 'vape')),
    ('drink', ('drink', 'beer', 'bottle', 'sip')),
    ('chat', ('chat', 'talk', 'convers', 'phone', 'cellphone')),
    ('bar', ('bar', 'bartender', 'tap', 'counter')),
    ('lean', ('lean', 'wall')),
    ('idle_stand', ('stand', 'idle', 'wait', 'arms_crossed')),
)
# L18.3: guard and standing posts are on duty; seats, leaning, bar, drink,
# smoke, chat and terminal/work spots are off duty.
ON_DUTY_KINDS = ('guard', 'idle_stand')
OFF_DUTY_KINDS = ('sit', 'work', 'smoke', 'drink', 'chat', 'bar', 'lean')
POST_KINDS = ON_DUTY_KINDS + OFF_DUTY_KINDS
SIT_TOKENS = ('sit', 'sits', 'sitting')
TOKEN_WORDS = {'sit', 'bar', 'bartender', 'tap', 'counter', 'lean', 'wall', 'box',
               'work', 'desk', 'crate', 'sip'}

def read(path):
    return json.loads(path.read_text())

def distance(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])

def point(pos, confidence, source):
    return {'pos': [round(float(x), 2) for x in pos], 'confidence': confidence, 'source': source}

def word_match(name, word):
    if word == 'sit':
        return any(t in SIT_TOKENS for t in re.split(r'[^a-z0-9]+', name))
    if word in TOKEN_WORDS:
        return word in re.split(r'[^a-z0-9]+', name)
    return word in name

# Homeless, vendor/stall, DJ, adult, corpse, and quest-reinforcement workspots
# are NEVER valid garrison posts (lead L22 / D2 / D4.3 / E-SYS-3).
# Substring matches apply to the leaf + its last 2 parent segments (not the top
# venue prefab name, so `loc_q105_dollhouse` is never misread as `doll`).
EXCLUDED_PATH_SUBSTRS = (
    'homeless', 'beggar', 'junkie',
    'fluff_vendor', 'market_stall', 'shopkeeper', 'cashier', 'merchant',
    'bartender', 'ripperdoc', 'croupier', 'krupier',
    'prostitute', 'joytoy', 'stripper',
    'reinforcement', 'reinforcemet', 'reinforce', 'reinforcment',
)
EXCLUDED_PATH_TOKENS = frozenset((
    'hobo', 'vendor', 'vendors', 'kiosk', 'stall', 'barman', 'dj',
    'sex', 'doll', 'corpse', 'dead', 'jotaro', 'reinfo',
))
COMBAT_RECORD_WORDS = (
    'ranged', 'range', 'melee', 'grunt', 'guard', 'security', 'netrunner',
    'sniper', 'shotgun', 'heavy', 'elite', 'officer', 'patrol', 'rifle',
    'handgun', 'fists', 'hadgun', 'oficer', 'smg', 'lmg', 'hmg', 'gunner',
    'marksman', 'soldier', 'trooper', 'militia', 'mercenary', 'merc',
    'bodyguard', 'bouncer', 'enforcer', 'thug', 'gangster', 'ganger',
    'sentry', 'swat', 'assault', 'grenadier', 'goon', 'enemy', 'enemies',
    'hostile', 'miniboss', 'boss', 'hooligan', 'menace', 'strongarm',
    'defender', 'franged', 'hmelee', 'fmelee', 'rifleman', 'handgunner',
    'shotgunner', 'cyberpsycho', 'psycho', 'raider',
)
NONCOMBAT_RECORD_WORDS = (
    'non_combat', 'citizen', 'civilianguard', 'civilian', 'vendor', 'bartender',
    'barkeep', 'dj', 'dancer', 'prostitute', 'joytoy', 'stripper', 'ripperdoc',
    'croupier', 'krupier', 'child', 'kid', 'homeless', 'hobo', 'beggar',
    'junkie', 'corpse', 'dead', 'drone', 'robot', 'mech', 'droid', 'minotaur',
    'turret', 'vehicle', 'car', 'van', 'av', 'hologram',
)
QUEST_EXCLUDE_ENTRY_WORDS = (
    'reinfo', 'reinforcement', 'reinforcemet', 'chase', 'escape', 'flee',
    'dead', 'corpse', 'drone', 'robot', 'mech', 'droid', 'jotaro',
)


def is_excluded_spot_path(path, debug=''):
    """True if this spot path/leaf belongs to a vendor, hobo, DJ, adult, corpse,
    or quest-reinforcement workspot (D4.3 / E-SYS-3)."""
    parts = [p.lstrip('#').lower() for p in clean_path(path).split('/') if p]
    # Check leaf and immediate parent prefab/decoset folders (never top venue id).
    tail = parts[-3:] if len(parts) > 3 else parts[-2:]
    if debug:
        tail.append(str(debug).lower())
    joined = '/'.join(tail)
    if any(word in joined for word in EXCLUDED_PATH_SUBSTRS):
        return True
    tokens = set(re.split(r'[^a-z0-9]+', joined))
    return bool(tokens & EXCLUDED_PATH_TOKENS)


def is_combat_community(entry_row):
    """True if a catalogue community entry represents a standing human combatant
    (Tier 1 under D2 / E-SYS-2)."""
    entry = str(entry_row.get('entry') or '').lower()
    record = str(entry_row.get('record') or '').lower()
    spawner = str(entry_row.get('ref') or '').lower()
    phase = str(entry_row.get('phase') or '').lower()
    role = str(entry_row.get('role') or '').lower()
    blob = f'{spawner} {entry} {phase}'
    tokens = set(re.split(r'[^a-z0-9]+', f'{blob} {record}'))
    if any(w in blob for w in QUEST_EXCLUDE_ENTRY_WORDS):
        return False
    if any(w in record for w in NONCOMBAT_RECORD_WORDS):
        return False
    if role == 'combat':
        return True
    if any(w in record for w in COMBAT_RECORD_WORDS):
        return True
    if tokens & {'guard', 'bouncer', 'security', 'ganger', 'enemy', 'sniper', 'thug', 'merc', 'bodyguard'}:
        return True
    return False


def is_unseatable_workspot(row):
    """True if this worldAISpotNode cannot be entered by a single relaxed
    AIUseWorkspotCommand: patrol walks, multi-actor synced spots, combat-only
    aim/cover/alert_state spots, dynamic template spots, or prestate truck spots."""
    if not row:
        return False
    name = Path(str(row.get('workspot') or '').replace('\\', '/')).stem.lower()
    if (name.startswith('patrolling_') or name.startswith('synced__')
            or '__aim__' in name or '__cover__' in name):
        return True
    blob = f"{row.get('path') or ''} {row.get('debug') or ''}".lower()
    return ('_alert_state' in blob or '_ws_dynamic_' in blob or 'prestate_truck_ws' in blob)


# Open-world crowd / chat / community workspots are owned by the ambient crowd
# system, which keeps spawning its own NPCs on them in the clean slate. A
# garrison unit assigned to one can be double-booked (AIUseWorkspotCommand
# fails) or jump to a scene entry that overlaps a neighbouring post (D4.2,
# double-booked workspots). Outside the venue's own tree they are never a safe
# garrison seat, so the spot stays a standing post with no spot_ref.
AMBIENT_CROWD_PATH_WORDS = (
    'community_prefab', '_chats_prefab', 'crowd_ws_', '_crowd_', 'cs_go_ws_',
    'lowlife_template',
)


def is_ambient_crowd_workspot(path):
    """True for a workspot owned by the open-world crowd/chat/community layer."""
    low = clean_path(path).lower()
    return any(word in low for word in AMBIENT_CROWD_PATH_WORDS)


def spot_kind(row):
    if is_excluded_spot_path(row.get('path'), row.get('debug')) or is_unseatable_workspot(row):
        return 'civilian'
    name = (Path(str(row.get('workspot') or '').replace('\\', '/')).stem or str(row.get('debug') or '')).lower()
    if not name:
        return 'unknown'
    for kind, words in SPOT_KINDS:
        if any(word_match(name, word) for word in words):
            return kind
    return 'unknown'

def spot_duty(kind):
    return 'on' if kind in ON_DUTY_KINDS else 'off'

# ------------------------------------------------------------- inside a venue

def clean_path(path):
    return str(path or '').partition(';')[0]

def under_prefab(path, prefab):
    """A world path lies under a venue spec prefab ref or full prefab path."""
    prefab = str(prefab)
    if prefab.startswith('$'):
        base = clean_path(prefab)
        got = clean_path(path)
        return got == base or got.startswith(base + '/')
    name = prefab.lstrip('#')
    for raw in clean_path(path).split('/'):
        seg = raw.lstrip('#')
        if seg == name or seg.startswith(name + '_prefab'):
            return True
    return False

def inside_venue(path, venue, prefabs):
    """L18.1: the venue's own location prefab tree (catalogue key) or a spec
    prefab. A tagged `#loc_<venue>` root counts as the prefab tree."""
    if not path:
        return False
    for raw in clean_path(path).split('/'):
        seg = raw.lstrip('#')
        if seg == venue or seg.startswith(venue + '_prefab'):
            return True
    return any(under_prefab(path, prefab) for prefab in prefabs)

def spread(points, start, cap):
    """Greedy farthest-point pick (floors count 3x), so the kept posts cover
    the venue's rooms and floors instead of one crowded corner."""
    if len(points) <= cap:
        return points
    def gap(a, b): return math.hypot(distance(a, b), 3 * (a[2] - b[2]))
    first = min(points, key=lambda p: gap(p['pos'], start))
    kept, rest = [first], [p for p in points if p is not first]
    best = {id(p): gap(p['pos'], first['pos']) for p in rest}
    while len(kept) < cap and rest:
        nxt = max(rest, key=lambda p: (best[id(p)], p['pos']))
        kept.append(nxt); rest.remove(nxt)
        for p in rest: best[id(p)] = min(best[id(p)], gap(p['pos'], nxt['pos']))
    return kept

def fill_ring(posts, count, center, radius, breach, spots, all_spots=None):
    """Generated guard posts on rings around the area centre, spread evenly
    from the bearing opposite the main breach point, then on a tighter and a
    wider ring if the 2 m spacing rule rejects a point (L5). With all_spots
    set, only points whose nearest spot is inside the venue are allowed
    (L18.5)."""
    start = math.atan2(center[1] - breach[1], center[0] - breach[0])
    added = []
    # E-SYS-7.4: a ring point takes a floor height only from a real (vanilla)
    # spot within 8 m horizontally; with none, the area centre's floor. A
    # centre that does not sit on the area's own ground (real spots well above
    # it, or ground well below it, i.e. a multi-floor venue) is doubtful, so its
    # ring keeps the old nearest-spot heights rather than raising or lowering
    # every point. Never move a point below the area's lowest real floor.
    if spots:
        floor = min(float(s['pos'][2]) for s in spots)
        doubtful = center[2] < floor - 0.5 or center[2] > floor + 3.0
    else:
        doubtful = False
    def z_at(p):
        if not spots:
            return center[2]
        if doubtful:
            near = sorted(spots, key=lambda s: (distance(p, s['pos']), s['pos']))[:3]
            zs = sorted(float(s['pos'][2]) for s in near)
            mid = len(zs) // 2
            return zs[mid] if len(zs) % 2 else (zs[mid-1] + zs[mid]) / 2
        near = [s for s in spots if distance(p, s['pos']) <= 8.0]
        if not near:
            return center[2]
        return float(min(near, key=lambda s: (distance(p, s['pos']), s['pos']))['pos'][2])
    for factor in (0.5, 0.35, 0.65):
        need = count - len(added)
        if need <= 0:
            break
        for i in range(need):
            angle = start + 2 * math.pi * i / need
            x = center[0] + radius * factor * math.cos(angle)
            y = center[1] + radius * factor * math.sin(angle)
            if all_spots:
                nearest = min(all_spots, key=lambda s: (distance([x, y], s['pos']), s['pos']))
                if not nearest.get('inside'):
                    continue
            cand = point([x, y, z_at([x, y])], 'generated', 'deficit fill ring ' + str(factor))
            cand['spot_kind'] = 'guard'
            cand['duty'] = 'on'
            # Only an inside-restricted ring is inside the venue (L18.5).
            cand['_inside'] = all_spots is not None
            if all(math.dist(cand['pos'], q['pos']) >= 2.5 for q in posts + added):
                added.append(cand)
    return added

# ---------------------------------------------------------------- patrol routes

def venue_of(path):
    """Top-level location prefab of a node ref path (mine-venues.py's rule)."""
    if not path or not path.startswith('$/'):
        return None
    segs = path[2:].split('/')
    for s in segs:
        if s.lstrip('#{').startswith('loc_'):
            return re.sub(r'_prefab[A-Z0-9]{7}$', '', s.lstrip('#{').replace('{', '').replace('}', ''))
    for s in segs[3:]:
        if re.search(r'_prefab[A-Z0-9]{7}$', s):
            return re.sub(r'_prefab[A-Z0-9]{7}$', '', s.lstrip('#{'))
    return None

def node_of(venue, node_ids):
    """Catalogue venue key -> node id. The two aliased venues are the only
    places where the classification id and the prefab name differ."""
    if not venue:
        return None
    if venue in node_ids:
        return venue
    if venue in NODE_ALIASES:
        return NODE_ALIASES[venue]
    for ident in node_ids:
        if venue.startswith(ident + '_') or ident.startswith(venue + '_'):
            return ident
    return None

def inside_zones(pos, zones):
    return any(distance(pos, c) <= r and abs(pos[2] - c[2]) <= 35 for c, r in zones)

def load_authored(node_ids):
    """Authored routes and per-node route targets. Every authoring mistake is
    a build failure, not a silent drop: unknown node, short route, long leg,
    missing reason."""
    doc = read(AUTHORED)
    targets = {}
    for ident, override in sorted((doc.get('nodes') or {}).items()):
        if ident not in node_ids:
            raise SystemExit('patrol_routes.json: unknown node ' + repr(ident))
        value = override.get('routes_target')
        if not isinstance(value, int) or isinstance(value, bool) or value < 0:
            raise SystemExit('patrol_routes.json: routes_target for ' + ident + ' must be a non-negative integer')
        if not str(override.get('why') or '').strip():
            raise SystemExit('patrol_routes.json: routes_target for ' + ident + ' needs a why')
        targets[ident] = value
    routes = {}
    seen = set()
    for route in doc.get('routes') or []:
        ident = route.get('node')
        if ident not in node_ids:
            raise SystemExit('patrol_routes.json: unknown node ' + repr(ident))
        rid = route.get('id')
        if not isinstance(rid, str) or not rid.strip():
            raise SystemExit('patrol_routes.json: route without an id on ' + ident)
        if (ident, rid) in seen:
            raise SystemExit('patrol_routes.json: duplicate route ' + rid + ' on ' + ident)
        seen.add((ident, rid))
        if route.get('kind') not in ROUTE_KINDS:
            raise SystemExit('patrol_routes.json: route ' + rid + ' needs kind ' + '/'.join(ROUTE_KINDS))
        if route.get('mode') not in ROUTE_MODES:
            raise SystemExit('patrol_routes.json: route ' + rid + ' needs mode ' + '/'.join(ROUTE_MODES))
        if not str(route.get('why') or '').strip():
            raise SystemExit('patrol_routes.json: route ' + rid + ' needs a why')
        points = route.get('points') or []
        if len(points) < 2:
            raise SystemExit('patrol_routes.json: route ' + rid + ' has fewer than 2 points')
        clean = []
        for spot in points:
            pos = spot.get('pos')
            if not isinstance(pos, list) or len(pos) != 3 or not all(isinstance(x, (int, float)) for x in pos):
                raise SystemExit('patrol_routes.json: route ' + rid + ' has a malformed pos')
            if not str(spot.get('stands_on') or '').strip():
                raise SystemExit('patrol_routes.json: route ' + rid + ' point needs stands_on')
            clean.append(([float(x) for x in pos], spot['stands_on']))
        for (a, _), (b, _) in zip(clean, clean[1:]):
            if math.dist(a, b) > 40:
                raise SystemExit('patrol_routes.json: route ' + rid + ' has a leg over 40 m')
        routes.setdefault(ident, []).append({'id': rid, 'kind': route['kind'], 'mode': route['mode'],
                                             'why': route['why'], 'points': clean})
    return targets, routes

OVERRIDE_KEYS = frozenset(('why', 'area_pos', 'area_radius', 'breaches',
                           'spot_z_min', 'spot_z_max'))


def load_overrides(node_ids):
    """Hand-authored anchor overrides for the flagship venues ISS-04 names.

    Every key is validated so a typo fails the build instead of silently
    keeping a wrong anchor. The file only moves a node's search area, supplies
    a verified breach point, or bounds its spots; posts, routes, boss seats and
    lift links stay derived."""
    if not OVERRIDES.exists():
        return {}
    doc = read(OVERRIDES)
    nodes = doc.get('nodes') or {}
    if not isinstance(nodes, dict):
        raise SystemExit('node_anchor_overrides.json: nodes must be an object')
    for ident, override in sorted(nodes.items()):
        if ident not in node_ids:
            raise SystemExit('node_anchor_overrides.json: unknown node ' + repr(ident))
        if not isinstance(override, dict):
            raise SystemExit('node_anchor_overrides.json: ' + ident + ' must be an object')
        unknown = sorted(set(override) - OVERRIDE_KEYS)
        if unknown:
            raise SystemExit('node_anchor_overrides.json: ' + ident + ' has unknown key(s) ' + ', '.join(unknown))
        if not str(override.get('why') or '').strip():
            raise SystemExit('node_anchor_overrides.json: ' + ident + ' needs a why')
        if 'area_pos' in override:
            pos = override['area_pos']
            if (not isinstance(pos, list) or len(pos) != 3
                    or not all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in pos)):
                raise SystemExit('node_anchor_overrides.json: ' + ident + ' area_pos must be [x, y, z]')
        if 'area_radius' in override:
            radius = override['area_radius']
            if not isinstance(radius, (int, float)) or isinstance(radius, bool) or radius <= 0:
                raise SystemExit('node_anchor_overrides.json: ' + ident + ' area_radius must be positive')
        if 'breaches' in override:
            breaches = override['breaches']
            if not isinstance(breaches, list) or not breaches:
                raise SystemExit('node_anchor_overrides.json: ' + ident + ' breaches must be a non-empty list')
            for breach in breaches:
                if not isinstance(breach, dict):
                    raise SystemExit('node_anchor_overrides.json: ' + ident + ' breach must be an object')
                pos = breach.get('pos')
                if (not isinstance(pos, list) or len(pos) != 3
                        or not all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in pos)):
                    raise SystemExit('node_anchor_overrides.json: ' + ident + ' breach pos must be [x, y, z]')
                if not str(breach.get('source') or '').strip():
                    raise SystemExit('node_anchor_overrides.json: ' + ident + ' breach needs a source')
        z_min, z_max = override.get('spot_z_min'), override.get('spot_z_max')
        for name, value in (('spot_z_min', z_min), ('spot_z_max', z_max)):
            if value is not None and (not isinstance(value, (int, float)) or isinstance(value, bool)):
                raise SystemExit('node_anchor_overrides.json: ' + ident + ' ' + name + ' must be a number')
        if z_min is not None and z_max is not None and z_min > z_max:
            raise SystemExit('node_anchor_overrides.json: ' + ident + ' spot_z_min exceeds spot_z_max')
    return nodes


def override_z_ok(override, z):
    """True when a spot height is inside the node's override band."""
    if not override:
        return True
    z_min, z_max = override.get('spot_z_min'), override.get('spot_z_max')
    return (z_min is None or z >= z_min) and (z_max is None or z <= z_max)


def tokenize(text):
    """Split a name on separators and camel case, keeping digit stems.

    Same rule as tools/garrison-layer.py: ``pat`` must not match ``path`` or
    ``carpet``, while ``patrol_001`` still yields ``patrol``.
    """
    split = re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", str(text))
    split = re.sub(r"(?<=[A-Za-z])(?=[0-9])", "_", split).lower()
    tokens = set()
    for token in re.split(r"[^a-z0-9]+", split):
        if not token:
            continue
        tokens.add(token)
        stem = re.sub(r"[0-9]+$", "", token)
        if stem:
            tokens.add(stem)
        if stem.endswith("ies") and len(stem) > 4:
            tokens.add(stem[:-3] + "y")
        elif stem.endswith("es") and len(stem) > 4:
            tokens.add(stem[:-2])
        elif stem.endswith("s") and len(stem) > 3:
            tokens.add(stem[:-1])
    return tokens

def spline_names(spline):
    """The debug name and the ref's last segment: both name the spline."""
    ref = str(spline.get('ref') or '').partition(';')[0]
    return str(spline.get('debug') or '') + ' ' + ref.rsplit('/', 1)[-1]

def classify_spline(spline):
    """(match, drop reason): match is 'patrol' or 'role'; L9's name rule."""
    tokens = tokenize(spline_names(spline))
    for word in SPLINE_EXCLUDE_WORDS:
        if word in tokens:
            return None, 'exclude:' + word
    for word in PATROL_WORDS:
        if word in tokens:
            return 'patrol', None
    for word in GUARD_ROLE_WORDS:
        if word in tokens:
            return 'role', None
    return None, 'no-patrol-word'

def split_vanilla(splines):
    """Keep guard walks, record the rest with the reason they were dropped.

    The drops stay in vanilla_patrols.json so a later agent can see what the
    filter excluded and why (A5b).
    """
    kept, dropped = [], []
    for spline in sorted(splines, key=lambda s: (s.get('sector', ''), s.get('gid', ''))):
        match, reason = classify_spline(spline)
        if match:
            kept.append({**spline, 'match': match})
        else:
            dropped.append({**spline, 'reason': reason})
    return kept, dropped

def load_vanilla_doc():
    doc = read(VANILLA)
    # Re-split from the whole set so changed word lists re-evaluate old drops.
    source = []
    for bucket in ('splines', 'dropped'):
        for spline in doc.get(bucket) or []:
            source.append({k: v for k, v in spline.items() if k not in ('reason', 'match')})
    kept, dropped = split_vanilla(source)
    return doc, kept, dropped

def vanilla_by_node(splines, zones_by_node):
    """Assign each vanilla spline to one node: its ref path's venue prefab
    wins; a spline under a generic prefab goes to the only node whose area
    holds any of its points."""
    node_ids = set(zones_by_node)
    result = {ident: [] for ident in node_ids}
    seen = set()
    for spline in sorted(splines, key=lambda s: (s.get('sector', ''), s.get('gid', ''))):
        points = spline.get('points') or []
        if len(points) < 2:
            continue
        ident = node_of(venue_of(spline.get('ref')), node_ids)
        if ident is not None:
            if not any(inside_zones(p, zones_by_node[ident]) for p in points):
                continue
        else:
            hits = [n for n, zones in zones_by_node.items() if any(inside_zones(p, zones) for p in points)]
            if len(hits) != 1:
                continue
            ident = hits[0]
        sig = (ident, tuple(tuple(round(x, 2) for x in p) for p in points))
        if sig in seen:
            continue
        seen.add(sig)
        result[ident].append(spline)
    return result

def classify_kind(points, center, radius, boss, breaches):
    """approach ends at the boss seat, perimeter stays out near the ring,
    interior is everything else."""
    if math.dist(points[-1], boss) + 5 < math.dist(points[0], boss) and math.dist(points[-1], boss) <= 20:
        return 'approach'
    mean = sum(distance(p, center) for p in points) / len(points)
    return 'perimeter' if mean > 0.7 * radius else 'interior'

def route_point(p):
    return [round(float(x), 2) for x in p]

def near_breach(pos, breach_points, limit=12.0):
    return any(distance(pos, b) <= limit for b in breach_points)

def vanilla_routes(splines, center, radius, boss, breaches):
    breach_points = [b['pos'] for b in breaches]
    out = []
    for spline in splines:
        points = [route_point(p) for p in spline['points']]
        kind = classify_kind(points, center, radius, boss, breaches)
        # L18.4: a perimeter route stays within 12 m of a breach point; an
        # inside route the area rule called perimeter is an interior walk.
        if kind == 'perimeter' and not all(near_breach(p, breach_points) for p in points):
            kind = 'interior'
        out.append({'id': None,
                    'kind': kind,
                    'mode': 'loop' if spline.get('looped') else 'pingpong',
                    'confidence': 'vanilla',
                    'match': spline.get('match') or 'role',
                    'source': 'vanilla spline ' + str(spline.get('debug') or 'unnamed')
                              + ' sector:' + str(spline.get('sector')) + '#' + str(spline.get('gid')),
                    'points': points})
    return out

def authored_routes(routes):
    out = []
    for route in routes:
        out.append({'id': None, 'kind': route['kind'], 'mode': route['mode'],
                    'confidence': 'authored',
                    'source': 'patrol_routes.json#' + route['id'],
                    'points': [route_point(p) for p, _ in route['points']],
                    'stands_on': [stands for _, stands in route['points']],
                    'why': route['why']})
    return out

def segment_distance(p, a, b):
    ab = [b[i] - a[i] for i in range(3)]
    ap = [p[i] - a[i] for i in range(3)]
    den = sum(x * x for x in ab)
    t = 0.0 if den == 0 else max(0.0, min(1.0, sum(ap[i] * ab[i] for i in range(3)) / den))
    return math.dist(p, [a[i] + t * ab[i] for i in range(3)])

def vanilla_covers_posts(posts, routes, limit=10.0, share=0.5):
    if not posts or not routes:
        return False
    hit = 0
    for post in posts:
        p = post['pos']
        if any(segment_distance(p, a, b) <= limit for r in routes for a, b in zip(r['points'], r['points'][1:])):
            hit += 1
    return hit >= share * len(posts)

def median_post_z(posts):
    zs = sorted(float(p['pos'][2]) for p in posts)
    mid = len(zs) // 2
    return zs[mid] if len(zs) % 2 else (zs[mid - 1] + zs[mid]) / 2


def defended_floor_z(posts):
    """The highest real post cluster with more than one post.

    A venue's median post height can sit on street filler while the defended
    floor is the cell block or 19F hideout above it (mq062, H6 19F). The
    highest cluster is the floor a raid must reach; target-floor selection
    then weighs the posts around each individual lift floor, so a street
    cluster never wins over the guarded floor just because it is busier."""
    groups = [(z, ps) for z, ps in floor_groups(posts) if len(ps) >= 2]
    if groups:
        return max(groups, key=lambda g: (g[0], len(g[1])))[0]
    return max((float(p['pos'][2]) for p in posts), default=0.0)


# E-SYS-10 (S18): lifts. A terminal is a wall panel ~1.5 m above the cab floor
# (122 audited lifts: median 1.5 m above the car's rest height), so a floor's z
# is its terminal's z less that lift's own offset. The QC raid on the server
# room (basement at z -25, street 37 m above its door) showed what goes wrong
# otherwise: the old link chose both floors by the basement door and boss, so
# ground == target, no lift was used, and the attackers stood on the street.
LIFT_PANEL_OFFSET_M = 1.5
LIFT_GROUND_FROM_STAGING_M = 10.0
LIFT_TARGET_FROM_FLOOR_M = 4.5
LIFT_GROUND_ROAD_BAND_M = 10.0
LIFT_GROUND_ROAD_RADIUS_M = 200.0


def road_near_floor(roads, floor, center, radius):
    """True when a road node sits at this cab floor's height and near it.

    The road network is the street ground truth: a cab floor that matches a
    road outside the node's area is the floor an attacker can walk to."""
    px, py = floor['panel'][0], floor['panel'][1]
    return any(abs(float(r[4]) - floor['z']) <= LIFT_GROUND_ROAD_BAND_M
               and math.hypot(float(r[2]) - px, float(r[3]) - py) <= LIFT_GROUND_ROAD_RADIUS_M
               and math.dist(r[2:5], center) > radius
               for r in roads)


def road_grade_near(roads, pos, center, radius):
    """Nearest road z around a lift entrance, or None."""
    candidates = [r for r in roads
                  if abs(math.hypot(float(r[2]) - pos[0], float(r[3]) - pos[1])) <= LIFT_GROUND_ROAD_RADIUS_M
                  and math.dist(r[2:5], center) > radius]
    if not candidates:
        return None
    road = min(candidates, key=lambda r: (abs(float(r[4]) - pos[2]),
                                          math.hypot(float(r[2]) - pos[0], float(r[3]) - pos[1]), r[0]))
    return float(road[4])


def floor_post_weight(floor, posts):
    """Posts near a cab floor, on-duty posts counting double."""
    return sum(2 if p.get('duty') == 'on' else 1 for p in posts
               if abs(float(p['pos'][2]) - floor['z']) <= LIFT_TARGET_FROM_FLOOR_M)


def lift_links_and_entry(lifts, bad_lifts, bad_floors, device_by_id, center, radius,
                         staging_pos, posts, roads):
    """Lift links for a node, and its lift entry when the node needs one.

    A lift's ground floor is the street-grade floor nearest the venue's median
    road grade; only a lift with no street-grade floor falls back to the floor
    nearest the staging point. Its target is the other floor with the most
    garrison posts. That replaces the old median-post/4.5 m test, which called
    H6 19F, mq062's cell block and Rosebud's club unreachable. A link the node
    does not need keeps target == ground, so the raid never rides it. Returns
    (links, entry); entry has the ground-floor entrance (the new breach point)
    and the target-floor exit (the first interior waypoint), or is None."""
    defended_z = defended_floor_z(posts) if posts else staging_pos[2]
    near_grades = sorted(float(r[4]) for r in roads
                         if math.hypot(float(r[2]) - center[0], float(r[3]) - center[1])
                         <= LIFT_GROUND_ROAD_RADIUS_M
                         and math.dist(r[2:5], center) > radius)
    road_grade = near_grades[len(near_grades) // 2] if near_grades else None
    links, candidates = [], []
    for lift in lifts:
        car_id = str(lift['id'])
        if car_id in bad_lifts or any(str(f['terminal']) in bad_lifts for f in lift.get('floors', [])):
            continue
        floors, positions = [], []
        for floor in lift.get('floors', []):
            terminal_id = str(floor['terminal'])
            pos = device_by_id.get(terminal_id, {}).get('nodePosition', {})
            if terminal_id in bad_floors or not all(k in pos for k in ('X', 'Y', 'Z')):
                continue
            positions.append([pos[k] for k in ('X', 'Y', 'Z')])
            floors.append({'index': floor['index'], 'panel': [float(pos[k]) for k in ('X', 'Y', 'Z')]})
        if lift.get('pos'):
            positions.append(lift['pos'])
        if len(floors) < 2 or not any(distance(p, center) <= radius for p in positions):
            continue
        offset = LIFT_PANEL_OFFSET_M
        if lift.get('pos'):
            rest = min((f['panel'][2] - float(lift['pos'][2]) for f in floors), key=abs)
            if 0.8 <= rest <= 2.0:
                offset = rest
        for f in floors:
            f['z'] = round(f['panel'][2] - offset, 2)
        floors.sort(key=lambda f: f['index'])

        street_floors = [f for f in floors if road_near_floor(roads, f, center, radius)]
        if street_floors and road_grade is not None:
            # The venue's own street grade decides the ground floor. The
            # initial staging can sit on a club/basement door (metal club) or
            # on the defended deck (Paradise, H6); the road network does not.
            ground = min(street_floors,
                         key=lambda f: (abs(f['z'] - road_grade),
                                        abs(f['z'] - staging_pos[2]), f['index']))
        else:
            ground = min(floors, key=lambda f: (abs(f['z'] - staging_pos[2]), f['index']))

        ground_ok = (abs(ground['z'] - staging_pos[2]) <= LIFT_GROUND_FROM_STAGING_M
                     or ground in street_floors)
        target, weight = ground, 0
        if ground_ok:
            others = [f for f in floors if abs(f['z'] - ground['z']) > 2.5]
            if others:
                best = max(others, key=lambda f: (floor_post_weight(f, posts),
                                                  -abs(f['z'] - defended_z), -f['index']))
                because = floor_post_weight(best, posts)
                # A floor with two stray posts in a 72-post node is not the
                # defended floor (Konpeki's garage lift); a real cluster is.
                if because >= max(2, math.ceil(0.15 * len(posts))):
                    target, weight = best, because
        link = {'id': car_id, 'floors': [{'index': f['index'], 'z': f['z']} for f in floors],
                'ground_floor_idx': ground['index'],
                'target_floor_idx': target['index'] if target is not ground else ground['index'],
                'cab_capacity': 4, 'confidence': 'derived', 'source': 'lift audit and device registry'}
        links.append(link)
        if target is not ground:
            fit = (-weight,
                   abs(ground['z'] - staging_pos[2]),
                   abs(target['z'] - defended_z),
                   car_id)
            candidates.append((fit, link, ground, target))
    links.sort(key=lambda link: link['id'])
    if not candidates:
        return links, None
    _fit, chosen, ground, target = min(candidates, key=lambda c: c[0])
    car_id = chosen['id']
    # One lift carries the raid; any other qualifying lift stays inert.
    for link in links:
        if link is not chosen:
            link['target_floor_idx'] = link['ground_floor_idx']
    entry = {
        'entrance': point([ground['panel'][0], ground['panel'][1], ground['z']], 'derived',
                          f'lift:{car_id} floor {ground["index"]} entrance'),
        'exit': point([target['panel'][0], target['panel'][1], target['z']], 'derived',
                      f'lift:{car_id} floor {target["index"]} exit'),
    }
    return links, entry


# A staging road must be on the entrance's level (E-SYS-10: within 6 m of
# its height). The old search took the nearest road in plan view whatever
# its height, so freeways, decks and cliff roads 10-256 m off grade won
# (ISS-03). An off-grade road is now rejected; a 2.5 m band (first ISS-03 fix)
# also rejected the street beside a raised plaza and pushed 34 stagings
# 80-190 m out. Within the band, 35-60 m from the entrance is preferred (45 m
# ideal), up to 120 m if nothing nearer is on grade; otherwise None, and the
# caller stages at the breach height.
STAGING_LEVEL_BAND_M = 6.0
STAGING_MIN_M = 35.0
STAGING_PREFERRED_MAX_M = 60.0
STAGING_MAX_M = 120.0


def staging_near(roads, anchor_pos, center, radius):
    """A road node 35-120 m from anchor_pos (35-60 m preferred, nearest 45 m),
    outside the area and within STAGING_LEVEL_BAND_M of its height. Distances
    are 3D (the module's distance() is plan-view): a street above a basement
    node is outside its area even when it stands over the room. None means no
    road at the entrance's grade; the caller then stages at the breach."""
    on_grade = [r for r in roads
                if STAGING_MIN_M <= math.dist(r[2:5], anchor_pos) <= STAGING_MAX_M
                and math.dist(r[2:5], center) > radius
                and abs(float(r[4]) - anchor_pos[2]) <= STAGING_LEVEL_BAND_M]
    if not on_grade:
        return None
    road = min(on_grade, key=lambda r: (math.dist(r[2:5], anchor_pos) > STAGING_PREFERRED_MAX_M,
                                        abs(math.dist(r[2:5], anchor_pos) - 45), r[0]))
    return point(road[2:5], 'derived', 'road:' + str(road[0]))


def floor_groups(posts):
    ordered = sorted(posts, key=lambda p: (p['pos'][2], p['pos'][0], p['pos'][1]))
    groups = []
    for post in ordered:
        if groups and abs(post['pos'][2] - groups[-1][0]) <= 3:
            groups[-1][1].append(post)
        else:
            groups.append([post['pos'][2], [post]])
    return groups

def route_target(size, floors, override):
    if override is not None:
        return override
    units = round(HEADCOUNT_MID[size] * PATROL_SHARE[size])
    target = math.ceil(units / 3)
    return max(target, floors) if size == 'very_large' else target

def nearest_neighbour_chain(pool, start, used, key, budget=6):
    seq = [start]
    rest = [p for p in pool if p is not start]
    while len(seq) < budget and rest:
        last = seq[-1]['pos']
        cands = [p for p in rest if 4 <= math.dist(last, p['pos']) <= 15]
        if not cands:
            break
        fresh = [p for p in cands if key(p) not in used]
        nxt = min(fresh or cands, key=lambda p: (math.dist(last, p['pos']), p['pos']))
        seq.append(nxt)
        rest.remove(nxt)
    return seq

def best_chain(pool, used, key):
    best = None
    for start in sorted(pool, key=lambda p: p['pos']):
        seq = nearest_neighbour_chain(pool, start, used, key)
        if len(seq) < 2:
            continue
        fresh = sum(1 for p in seq if key(p) not in used)
        score = (fresh, len(seq),
                 round(sum(math.dist(a['pos'], b['pos']) for a, b in zip(seq, seq[1:])), 3), start['pos'])
        if best is None or score > best[0]:
            best = (score, seq)
    return best[1] if best else None

def generated_routes(posts, need, breaches, covered_zs, center_z=None):
    """Nearest-neighbour chains on one floor at a time (L9): 4-15 m between
    points, at most 6 points, legs at most 40 m. Posts are not reused while a
    floor still has two fresh ones. Prefers floors nearest center_z."""
    if need <= 0:
        return []
    groups = [(z, ps) for z, ps in floor_groups(posts) if len(ps) >= 2]
    if not groups:
        return []
    breach_points = [b['pos'] for b in breaches]
    key = lambda p: tuple(round(x, 2) for x in p['pos'])
    def broad(p):
        # L18.4: a perimeter route stays within 12 m of a breach point.
        return near_breach(p['pos'], breach_points, 12.0)
    used, seen, out = set(), set(), []
    order = sorted(
        groups,
        key=lambda g: (
            any(abs(g[0] - z) <= 3 for z in covered_zs),
            abs(g[0] - center_z) if center_z is not None else g[0],
            g[0],
        ),
    )
    while need > 0:
        progressed = False
        for z, floor in order:
            if need <= 0:
                break
            fresh = [p for p in floor if key(p) not in used]
            pool = fresh if len(fresh) >= 2 else floor
            seq = best_chain(pool, used, key)
            if not seq:
                continue
            sig = tuple(key(p) for p in seq)
            if sig in seen:
                continue
            seen.add(sig)
            used.update(key(p) for p in seq)
            points = [route_point(p['pos']) for p in seq]
            mode = 'loop' if math.dist(points[-1], points[0]) <= 15 else 'pingpong'
            kind = 'perimeter' if all(broad(p) for p in seq) else 'interior'
            out.append({'id': None, 'kind': kind, 'mode': mode, 'confidence': 'generated',
                        'source': 'generated nearest-neighbour chain floor z=' + str(round(z, 2)),
                        'points': points})
            need -= 1
            progressed = True
        if not progressed:
            break
    return out

def route_length(points):
    return sum(math.dist(a, b) for a, b in zip(points, points[1:]))

def route_too_similar(candidate, kept, limit=5.0, share=0.7):
    """True when most of a candidate's points lie on an already-kept route.

    Keeps two routes from walking the same corridor twice (A5b)."""
    segments = [(a, b) for r in kept for a, b in zip(r['points'], r['points'][1:])]
    if not segments:
        return False
    near = sum(1 for p in candidate['points']
               if min(segment_distance(p, a, b) for a, b in segments) <= limit)
    return near >= share * len(candidate['points'])

def rank_vanilla(routes):
    """Patrol-word routes before role-word routes, then the longer walk, then
    the id (A5b)."""
    return sorted(routes, key=lambda r: (0 if r['match'] == 'patrol' else 1,
                                         -route_length(r['points']), r['source']))

def merge_routes(ident, size, route_pool, center, radius, boss, breaches,
                 vanilla, authored, target):
    """At most `target` routes (L9, A5b): authored, then ranked vanilla
    spread apart, then generated for the rest. Generated chains walk
    `route_pool` (inside on-duty posts, L18.4)."""
    floors = len([g for g in floor_groups(route_pool) if len(g[1]) >= 2])
    limit = route_target(size, floors, target)
    chosen_authored = authored_routes(authored)[:limit]
    chosen_vanilla = []
    for route in rank_vanilla(vanilla_routes(vanilla, center, radius, boss, breaches)):
        if len(chosen_authored) + len(chosen_vanilla) >= limit:
            break
        if route_too_similar(route, chosen_authored + chosen_vanilla):
            continue
        chosen_vanilla.append(route)
    generated = []
    need = limit - len(chosen_authored) - len(chosen_vanilla)
    if need > 0 and not vanilla_covers_posts(route_pool, chosen_vanilla):
        covered_zs = [p[2] for r in chosen_vanilla + chosen_authored for p in r['points']]
        generated = generated_routes(route_pool, need, breaches, covered_zs, center[2])
    routes = chosen_vanilla + chosen_authored + generated
    for route in routes:
        route.pop('match', None)
    for seq, route in enumerate(routes, 1):
        route['id'] = ident + ':r' + str(seq)
    return routes

def spot_candidates(record, boss_name, communities, actors, spots_by_gid):
    """(entry, phase, spot, community path, community id) for a lore boss.

    The classification record is the fight record; a story record with the
    same person's resting poses is reached through cast_and_hubs' spot_ref
    tag (Kurt Hansen -> entry `kurtz`)."""
    entries = []
    tags = set()
    for actor in actors:
        if actor.get('name') != boss_name:
            continue
        ref = str(actor.get('spot_ref') or '')
        if ref.startswith('#'):
            tags.add(ref.lstrip('#'))
    for cid, community in communities.items():
        for entry in community.get('entries') or []:
            if entry.get('record') != record and entry.get('name') not in tags:
                continue
            for phase in entry.get('phases') or []:
                ids = (community.get('spots') or {}).get(f"{entry.get('name')}/{phase}") or []
                for gid in ids:
                    spot = spots_by_gid.get(str(gid))
                    if spot and spot.get('pos'):
                        entries.append({'entry': entry.get('name'), 'phase': phase, 'spot': spot,
                                        'path': community.get('path'), 'cid': cid})
    unique, seen = [], set()
    for cand in entries:
        key = (cand['entry'], cand['phase'], str(cand['spot'].get('gid')))
        if key not in seen:
            seen.add(key)
            unique.append(cand)
    return unique

def seat_score(cand):
    """A resting seat beats a fight arena (L12 item 2); default poses last."""
    workspot = Path(str(cand['spot'].get('workspot') or '').replace('\\', '/')).stem
    tokens = tokenize(' '.join([str(cand['entry']), str(cand['phase']), workspot]))
    score = 0
    if any(word in tokens for word in SPOT_COMBAT_WORDS):
        score -= 2
    if 'fake' in tokens:
        score -= 3  # a decoy duplicate of the person, not their seat
    if any(word in tokens for word in SPOT_SEAT_WORDS):
        score += 2
    if any(word in tokens for word in SPOT_REST_WORDS):
        score += 1
    if 'default' in tokens:
        score += 1
    return score

def boss_seat_choices(items, areas, communities, actors, spots_by_gid, overrides):
    """Choose each lore boss's vanilla spot inside its node's area. A spot
    farther than the area allows is not taken (L12 item 2)."""
    choices = {}
    for item in items:
        boss = item.get('boss') or {}
        record = boss.get('record')
        if not record:
            continue
        ident = item['id']
        _cat, _center, _radius, zones = areas[ident]
        override = overrides.get(ident, {})
        inside = [c for c in spot_candidates(record, boss.get('name'), communities, actors, spots_by_gid)
                  if inside_zones(c['spot']['pos'], zones)
                  and override_z_ok(override, c['spot']['pos'][2])]
        if not inside:
            continue
        def order(cand):
            pos = cand['spot']['pos']
            return (-seat_score(cand), round(min(distance(pos, c) for c, _r in zones), 3),
                    str(cand['spot'].get('gid')))
        choices[ident] = min(inside, key=order)
    return choices

def seat_doc(cand, spot_ref):
    spot = cand['spot']
    seat = {'pos': [round(float(x), 2) for x in spot['pos']]}
    if spot_ref:
        seat['spot_ref'] = spot_ref
    seat['entry'] = cand['entry']
    seat['phase'] = cand['phase']
    seat['confidence'] = 'vanilla'
    seat['source'] = 'community:' + str(cand['path'] or '#' + str(cand['cid'])) + '/' \
                     + str(cand['entry']) + '/' + str(cand['phase'])
    return seat

def ref_paths(gids):
    """globalNodeId -> the sector nodeRef path (FNV-1a 64 of the path)."""
    wanted = {str(g) for g in gids}
    found = {}
    for file in sorted((CACHE / 'sectors').glob('batch_*.jsonl')):
        with file.open() as f:
            for line in f:
                row = json.loads(line)
                if row.get('kind') == 'ref' and str(row.get('hash')) in wanted:
                    found.setdefault(str(row['hash']), str(row['path']).partition(';')[0])
        if len(found) == len(wanted):
            break
    return found

def loaded_prefabs_set():
    """Ground-truth set of quest-sector prefab names instantiated in clean-slate
    (mod phasePrefabs union unconditionally open kept_depot_phases BFS, E-SYS-1)."""
    from collections import deque
    loaded = set()
    # 1. Mod-owned phasePrefabs (cast_and_hubs, venue_phases, approved venues).
    cast = read(ROOT / 'data/clean-slate/cast_and_hubs.json')
    for e in cast.get('phase_prefabs') or []:
        ref = str(e.get('prefab') or '').lstrip('#')
        if ref:
            loaded.add(ref)
    vp = read(ROOT / 'data/clean-slate/venue_phases.json')
    for v in vp.get('venues') or []:
        for p in v.get('prefabs') or []:
            loaded.add(str(p).lstrip('#'))
    for pf in sorted((ROOT / 'data/venues/approved').glob('*.json')):
        v = read(pf)
        for p in v.get('prefabs') or []:
            loaded.add(str(p).lstrip('#'))
    # 2. Kept vanilla depot phases + unconditionally open child phases (phases.jsonl).
    cs_spec = read(ROOT / 'data/clean-slate/clean_slate_spec.json')
    kept = set()
    for item in (cs_spec.get('questphase') or {}).get('kept_depot_phases') or []:
        p = item.get('depot_path') or item.get('path') if isinstance(item, dict) else item
        if p:
            kept.add(str(p).replace('\\', '/').lower())
    phases_path = CACHE / 'phases.jsonl'
    if phases_path.exists():
        phases = {}
        with phases_path.open() as f:
            for line in f:
                r = json.loads(line)
                phases[str(r['phase']).replace('\\', '/').lower()] = r
        seen = set(kept)
        q = deque(kept)
        while q:
            cur = q.popleft()
            r = phases.get(cur)
            if not r:
                continue
            for ch in r.get('open_child_phases') or []:
                ck = str(ch).replace('\\', '/').lower()
                if ck not in seen:
                    seen.add(ck)
                    q.append(ck)
        for ph in seen:
            r = phases.get(ph)
            if not r:
                continue
            for pf in r.get('instance_prefabs') or []:
                ref = (pf.get('ref') if isinstance(pf, dict) else str(pf)).lstrip('#')
                if ref:
                    loaded.add(ref)
    return loaded


def spot_sector_loaded(spot, loaded_prefabs):
    """True if this worldAISpotNode's sector is streamed in clean-slate (E-SYS-1).
    exterior_*/interior_*/always_loaded_* always stream; quest_* requires an
    instantiated prefab segment in `loaded_prefabs`."""
    sector = str(spot.get('sector') or '').lower()
    if 'quest_' not in sector:
        return True
    path = clean_path(spot.get('path'))
    if not path:
        return False
    if path in loaded_prefabs:
        return True
    for raw in path.split('/'):
        seg = raw.lstrip('#')
        base = re.sub(r'_prefab[A-Z0-9]{7}$', '', seg)
        if seg in loaded_prefabs or base in loaded_prefabs:
            return True
    return False


_FOREIGN_PREFAB_RE = re.compile(r'^(?:sts_[a-z]{3}_[a-z0-9]+_[0-9]+|loc_sts_[a-z]{3}_[a-z0-9]+_[0-9]+|sq[0-9]{3}_pr_|q[0-9]{3}_pr_|mq[0-9]{3}_pr_|ce_[a-z]{3}_)')


def is_foreign_venue_path(path, venue, prefabs):
    """True if a spot path sits under a quest/streetstory prefab belonging to a
    DIFFERENT venue (E-SYS-3 / E61, e.g., #sts_bls_ina_101_streetstory at ina_05)."""
    if not path:
        return False
    own_key = venue.removeprefix('loc_').lower()
    prefab_bases = {re.sub(r'_prefab[A-Z0-9]{7}$', '', str(p).lstrip('#')).lower() for p in prefabs}
    for raw in clean_path(path).split('/'):
        seg = raw.lstrip('#').lower()
        base = re.sub(r'_prefab[A-Z0-9]{7}$', '', seg)
        if not _FOREIGN_PREFAB_RE.match(base):
            continue
        if base in prefab_bases or seg in prefab_bases:
            continue
        # Match venue's own quest/streetstory code prefix (e.g. sts_wat_nid_04 <-> loc_sts_wat_nid_04_netrunner_hideout)
        if base.startswith('sts_'):
            # Extract sts_<dist>_<subdist>_<num>
            m_seg = re.match(r'^(sts_[a-z]+_[a-z]+_[0-9]+)', base)
            m_own = re.match(r'^(sts_[a-z]+_[a-z]+_[0-9]+)', own_key)
            if m_seg and (not m_own or m_seg.group(1) != m_own.group(1)):
                return True
        elif base.startswith('loc_sts_'):
            m_seg = re.match(r'^loc_(sts_[a-z]+_[a-z]+_[0-9]+)', base)
            m_own = re.match(r'^(sts_[a-z]+_[a-z]+_[0-9]+)', own_key)
            if m_seg and (not m_own or m_seg.group(1) != m_own.group(1)):
                return True
        elif re.match(r'^(q|sq|mq)[0-9]{3}_pr_', base):
            qprefix = base.split('_')[0]
            if not own_key.startswith(qprefix + '_'):
                return True
        elif base.startswith('ce_'):
            if not own_key.startswith('ce_'):
                return True
    return False


def active_static_positions_by_node(items, catalogue, communities_by_id, spots_by_gid):
    """Map node_id -> list of (x, y, z) positions occupied by active layer='static'
    community entries so guard_posts never double-book a static NPC's chair (D4.2)."""
    specs_by_node = {}
    inline = read(ROOT / 'data/clean-slate/venue_phases.json')
    for v in inline.get('venues') or []:
        nid = v.get('node')
        if nid:
            specs_by_node.setdefault(nid, []).append(v)
    for item in items:
        ident = item['id']
        venue = ALIASES.get(ident, ident)
        p = ROOT / 'data/venues/approved' / (venue + '.json')
        if p.exists():
            v = read(p)
            specs_by_node.setdefault(v.get('node') or ident, []).append(v)
    # Index communities.json by short spawner ref (#name) for quick spot lookup.
    comm_by_ref = {}
    for cid, c in communities_by_id.items():
        path = str(c.get('path') or '')
        leaf = path.rsplit('/', 1)[-1] if path else ''
        if leaf:
            comm_by_ref.setdefault(leaf, []).append(c)
    out = {}
    for item in items:
        ident = item['id']
        venue = 'loc_ma_' + ident[len('hustle_'):] if ident.startswith('hustle_') else ALIASES.get(ident, ident)
        cat = catalogue.get(venue, {})
        cat_spots = {}
        for c in cat.get('communities') or []:
            if c.get('spot_pos'):
                key = (str(c.get('ref') or ''), str(c.get('entry') or ''))
                cat_spots.setdefault(key, []).append(c['spot_pos'])
        positions = []
        for spec in specs_by_node.get(ident, []):
            for entry in spec.get('communities') or []:
                if entry.get('layer') != 'static':
                    continue
                sp = str(entry.get('spawner') or '')
                en = str(entry.get('entry_name') or '')
                ph = str(entry.get('phase_name') or '')
                if (sp, en) in cat_spots:
                    positions.extend(cat_spots[(sp, en)])
                for comm in comm_by_ref.get(sp, []):
                    spots_map = comm.get('spots') or {}
                    if en and ph:
                        for gid in spots_map.get(f'{en}/{ph}') or []:
                            s = spots_by_gid.get(str(gid))
                            if s and s.get('pos'):
                                positions.append(s['pos'])
                    elif en:
                        for k, gids in spots_map.items():
                            if k.startswith(en + '/'):
                                for gid in gids:
                                    s = spots_by_gid.get(str(gid))
                                    if s and s.get('pos'):
                                        positions.append(s['pos'])
        out[ident] = positions
    return out


def combat_spots_by_gid(communities_by_id):
    """Map spot_gid (str) -> (comm_path, entry_name, phase, record) for every
    standing human combatant in communities.json (covers BOTH whole-community
    and single-entry spawners for Tier 1 under D2 / E-SYS-2)."""
    out = {}
    for cid, comm in communities_by_id.items():
        cpath = str(comm.get('path') or '#' + str(cid))
        leaf = cpath.rsplit('/', 1)[-1].lower()
        if any(w in leaf for w in ('reinfo', 'reinforce', 'reinforcment', 'reinforcemet',
                                   'escape', 'chase', 'kill_squad', 'dead', 'corpse')):
            continue
        spots_map = comm.get('spots') or {}
        if not spots_map:
            continue
        for entry in comm.get('entries') or []:
            ename = str(entry.get('name') or '')
            record = str(entry.get('record') or '')
            init_phase = str((entry.get('initial') or {}).get('phase') or '')
            row = {'ref': leaf, 'entry': ename, 'record': record, 'phase': init_phase, 'role': ''}
            if not is_combat_community(row):
                continue
            phases = entry.get('phases') or ([init_phase] if init_phase else [])
            # Prefer standing/default/initial phase first so we don't mix escape phases.
            ordered_phases = sorted(
                phases,
                key=lambda ph: (
                    0 if ph == init_phase else 1,
                    0 if 'default' in str(ph).lower() or 'start' in str(ph).lower() else 1,
                    str(ph),
                ),
            )
            for ph in ordered_phases:
                ph_low = str(ph).lower()
                if any(w in ph_low for w in ('escape', 'chase', 'flee', 'dead', 'corpse',
                                             'reinfo', 'reinforce', 'reinforcment', 'after_fight',
                                             'bossfight', 'combat_end')):
                    continue
                for gid in spots_map.get(f'{ename}/{ph}') or []:
                    out.setdefault(str(gid), (cpath, ename, str(ph), record))
    return out


def spec_prefabs_by_node(items):
    """Node id -> venue spec prefab refs/paths (L18.1).

    Approved venue files and the inline venues in venue_phases.json both name
    their node; a node can have several specs (Black Sapphire has two)."""
    out = {}
    inline = read(ROOT / 'data/clean-slate/venue_phases.json')
    for venue in inline.get('venues') or []:
        node = venue.get('node')
        if not node:
            continue
        refs = [str(ref) if str(ref).startswith('$') else str(ref).lstrip('#')
                for ref in venue.get('prefabs') or []]
        out.setdefault(node, set()).update(refs)
    for item in items:
        ident = item['id']; venue = ALIASES.get(ident, ident)
        path = ROOT / 'data/venues/approved' / (venue + '.json')
        if not path.exists():
            continue
        spec = read(path)
        node = spec.get('node') or ident
        refs = [str(ref) if str(ref).startswith('$') else str(ref).lstrip('#')
                for ref in spec.get('prefabs') or []]
        out.setdefault(node, set()).update(refs)
    return out

def build():
    items = [x for x in read(ROOT / 'data/venues/classification.json')['items'] if x['bucket'] == 'node']
    node_ids = {x['id'] for x in items}
    overrides = load_overrides(node_ids)
    stops = read(ROOT / 'tools/probes/tour_stops.json')['stops']
    catalogue = {x['venue']: x for x in read(CACHE / 'catalog.json')}
    communities = read(CACHE / 'communities.json')
    actors = read(ROOT / 'data/clean-slate/cast_and_hubs.json').get('overhaul_actors') or []
    hustles = {x['venue']: x for x in read(ROOT / 'data/venues/hustle_sites.json')['sites']}
    research_hustles = {x['venue']: x for x in read(CACHE / 'research/hustles/badlands_se1.json')['sites']}
    roads = read(ROOT / 'data/roads/nodes.json')
    registry = read(Path.home() / 'na-prop-scratch/world_res/base/worlds/03_night_city/_compiled/default/03_night_city.devices.json')
    devices = registry['Data']['RootChunk']['data']['Data']['unk1']
    device_by_id = {str(d.get('hash')): d for d in devices}
    doors = []
    for d in devices:
        if 'door' not in str(d.get('className', {})).lower():
            continue
        p = d.get('nodePosition', {})
        if all(k in p for k in ('X', 'Y', 'Z')):
            doors.append(([p[k] for k in ('X', 'Y', 'Z')], str(d.get('hash', ''))))
    spots = []
    for file in sorted((CACHE / 'sectors').glob('batch_*.jsonl')):
        with file.open() as f:
            for line in f:
                row = json.loads(line)
                if row.get('kind') == 'spot' and row.get('pos'):
                    spots.append(row)
    spots_by_gid = {str(spot.get('gid')): spot for spot in spots}
    lifts = read(CACHE / 'research/lifts/lift_audit_live.json')['lifts']
    excluded = read(ROOT / 'data/venues/lift_exclusions.json')
    bad_lifts = {str(x['id']) for x in excluded['lifts']}
    bad_floors = {str(x['id']) for x in excluded['floors']}
    targets, authored = load_authored(node_ids)
    vanilla_doc, vanilla_kept, vanilla_dropped = load_vanilla_doc()
    spec_prefabs = spec_prefabs_by_node(items)
    loaded_prefabs = loaded_prefabs_set()
    static_occupied = active_static_positions_by_node(items, catalogue, communities, spots_by_gid)
    combat_by_gid = combat_spots_by_gid(communities)
    areas = {}
    for item in items:
        ident = item['id']
        venue = 'loc_ma_' + ident[len('hustle_'):] if ident.startswith('hustle_') else ALIASES.get(ident, ident)
        cat = catalogue.get(venue, {})
        mine = [x for x in stops if x.get('classification_id') == ident or x.get('venue') == ident]
        if not mine and venue != ident:
            mine = [x for x in stops if x.get('venue') == venue]
        stop = mine[0] if mine else None
        # A venue with stops on several floors (Arasaka Tower: lobby, 142,
        # 388) is the union of its stop areas.
        zones = [(x['pos'], float(x['radius'])) for x in mine]
        if stop:
            center, radius = stop['pos'], float(stop['radius'])
        elif ident.startswith('hustle_'):
            h = hustles['loc_ma_' + ident[len('hustle_'):]]
            center = h.get('position')
            if not center:
                m = re.search(r'"position"\s*:\s*(\[[^\]]+\])', h.get('place', ''))
                center = json.loads(m.group(1)) if m else research_hustles.get(h['venue'], {}).get('place', {}).get('position')
            if not center:
                raise ValueError('Missing hustle position: ' + ident)
            radius = 40.0
        else:
            coords = [x['spot_pos'] for x in cat.get('communities', []) if x.get('spot_pos')]
            coords += [x['pos'] for x in cat.get('devices', []) if x.get('pos')]
            if not coords:
                raise ValueError('Missing area: ' + ident)
            center = [sum(p[i] for p in coords) / len(coords) for i in range(3)]; radius = 40.0
        zones = zones or [(center, radius)]
        override = overrides.get(ident, {})
        if 'area_pos' in override:
            center = [float(x) for x in override['area_pos']]
        if 'area_radius' in override:
            radius = float(override['area_radius'])
        if 'area_pos' in override or 'area_radius' in override:
            zones = [(center, radius)]
        areas[ident] = (cat, center, radius, zones)
    vanilla_nodes = vanilla_by_node(vanilla_kept, {ident: zones for ident, (_c, _x, _r, zones) in areas.items()})
    boss_choices = boss_seat_choices(items, areas, communities, actors, spots_by_gid, overrides)
    # Resolve world paths once: every spot in a node area (for spot_ref and the
    # inside test, L18.1/3) plus the boss-seat spots.
    all_zones = [(c, r) for (_c, _x, _r, zones) in areas.values() for c, r in zones]
    zone_gids = {str(s.get('gid')) for s in spots
                 if any(distance(s['pos'], c) <= r and abs(s['pos'][2] - c[2]) <= 35 for c, r in all_zones)}
    wanted = set(zone_gids)
    wanted.update(str(c['spot'].get('gid')) for c in boss_choices.values())
    paths = ref_paths(wanted)
    for s in spots:
        if str(s.get('gid')) in zone_gids:
            s['path'] = paths.get(str(s.get('gid')))
    boss_seats = {}
    for ident, cand in boss_choices.items():
        bspot = dict(cand['spot'], path=paths.get(str(cand['spot'].get('gid'))))
        bref = bspot['path'] if spot_sector_loaded(bspot, loaded_prefabs) else None
        boss_seats[ident] = seat_doc(cand, bref)
    stats = {'nodes': [], 'fallbacks': [], 'unresolved_spot_ref': 0}
    output = []
    for item in sorted(items, key=lambda x: x['id']):
        ident = item['id']
        venue = 'loc_ma_' + ident[len('hustle_'):] if ident.startswith('hustle_') else ALIASES.get(ident, ident)
        cat, center, radius, zones = areas[ident]
        prefabs = spec_prefabs.get(ident, set())
        override = overrides.get(ident, {})
        minimum = MINIMUM[item['size']]
        static_pos = static_occupied.get(ident, [])
        def inside(p): return any(distance(p, c) <= r and abs(p[2] - c[2]) <= 35 for c, r in zones)
        def near_static(p):
            return any(distance(p, sp) <= 0.5 and abs(p[2] - sp[2]) <= 1.2 for sp in static_pos)
        cat_communities = [x for x in cat.get('communities', []) if x.get('spot_pos')
                           and inside(x['spot_pos'])
                           and override_z_ok(override, x['spot_pos'][2])]
        local_all = [(s, inside_venue(s.get('path'), venue, prefabs))
                     for s in spots if inside(s['pos'])
                     and override_z_ok(override, s['pos'][2])]
        # Loaded, non-foreign spots only (D4.1 / E-SYS-1 / E-SYS-3): never seat
        # NPCs on an unloaded quest prefab or another venue's prefab.
        local = [(s, is_in) for s, is_in in local_all
                 if spot_sector_loaded(s, loaded_prefabs)
                 and not is_foreign_venue_path(s.get('path'), venue, prefabs)]

        def find_spot(pos, pool=None):
            """The sector spot a community entry stands on (exact position)."""
            best, best_d = None, None
            for s, _x in (pool if pool is not None else local_all):
                d = distance(s['pos'], pos)
                if best_d is None or (d, s['pos']) < (best_d, best['pos']):
                    best, best_d = s, d
            return best if best is not None and best_d <= 0.25 else None

        tier1_posts, tier2_posts, seen = [], [], {}
        def add_tier1(post):
            key = tuple(post['pos'])
            if key not in seen:
                seen[key] = post
                tier1_posts.append(post)
        def add_tier2(post):
            key = tuple(post['pos'])
            if key not in seen:
                seen[key] = post
                tier2_posts.append(post)

        # Tier 1 (`vanilla` / rank 0): standing vanilla combat entities FIRST,
        # matched BOTH via communities.json spot GIDs (whole-community + single-entry)
        # and via catalogue community entries, preserving neutral/relaxed workspots (D2).
        for s, is_inside in local_all:
            cinfo = combat_by_gid.get(str(s.get('gid')))
            if not cinfo:
                continue
            if not is_inside:
                continue
            if near_static(s['pos']):
                continue
            if is_foreign_venue_path(s.get('path'), venue, prefabs):
                continue
            if is_excluded_spot_path(s.get('path'), s.get('debug')):
                continue
            cpath, ename, ph, _rec = cinfo
            loaded = spot_sector_loaded(s, loaded_prefabs)
            if not loaded:
                if not ident.startswith('hustle_'):
                    continue
                kind = spot_kind(s)
                if kind in ('sit', 'work', 'bar'):
                    continue
                post = point(s['pos'], 'vanilla', 'community:' + cpath.rsplit('/', 1)[-1] + '/' + ename + '/' + ph)
                post['spot_kind'] = 'guard'
                post['duty'] = 'on'
                post['_inside'] = True
                add_tier1(post)
                continue
            kind = spot_kind(s)
            post = point(s['pos'], 'vanilla', 'community:' + cpath.rsplit('/', 1)[-1] + '/' + ename + '/' + ph)
            post['spot_ref'] = s['path'] if (s.get('path') and not is_unseatable_workspot(s)) else None
            post['spot_kind'] = kind if kind in POST_KINDS else 'guard'
            post['duty'] = spot_duty(post['spot_kind'])
            post['_inside'] = True
            add_tier1(post)

        for c in cat_communities:
            if not is_combat_community(c):
                continue
            if near_static(c['spot_pos']):
                continue
            spot = find_spot(c['spot_pos'], local_all)
            if spot is not None and is_foreign_venue_path(spot.get('path'), venue, prefabs):
                continue
            if spot is not None and is_excluded_spot_path(spot.get('path'), spot.get('debug')):
                continue
            loaded = (spot is not None and spot_sector_loaded(spot, loaded_prefabs))
            if spot is not None and not loaded:
                if not ident.startswith('hustle_'):
                    continue
                kind = spot_kind(spot)
                if kind in ('sit', 'work', 'bar'):
                    continue
                post = point(c['spot_pos'], 'vanilla', 'community:' + str(c.get('ref')) + '/' + str(c.get('entry')))
                post['spot_kind'] = 'guard'
                post['duty'] = 'on'
                post['_inside'] = True
                add_tier1(post)
                continue
            post = point(c['spot_pos'], 'vanilla', 'community:' + str(c.get('ref')) + '/' + str(c.get('entry')))
            if spot is not None:
                kind = spot_kind(spot)
                post['spot_ref'] = spot['path'] if (spot.get('path') and not is_unseatable_workspot(spot)) else None
                post['spot_kind'] = kind if kind in POST_KINDS else 'guard'
                post['duty'] = spot_duty(post['spot_kind'])
                post['_inside'] = inside_venue(spot.get('path'), venue, prefabs)
            else:
                if not ident.startswith('hustle_'):
                    continue
                post['spot_kind'] = 'guard'
                post['duty'] = 'on'
                post['_inside'] = True
            add_tier1(post)

        # Tier 2 (`derived` / rank 1): loaded non-vendor, non-hobo, non-static-occupied
        # vanilla civilian spots SECOND (D2 / D4.2 / D4.3).
        seats = []
        for s, is_inside in local:
            if near_static(s['pos']):
                continue
            kind = spot_kind(s)
            # An outside ambient-crowd workspot can be occupied by the open-world
            # crowd, so it stays a standing post (no spot_ref) that a garrison unit
            # cannot be double-booked on or teleported onto a neighbour's seat.
            seat_ref = s['path'] if s.get('path') else None
            crowd_owned = bool(seat_ref) and not is_inside and is_ambient_crowd_workspot(seat_ref)
            if crowd_owned:
                seat_ref = None
            if kind in ('sit', 'work'):
                # A seat without its workspot would stand a guard on the chair
                # (owner QC 2026-11-29), so a crowd-owned seat is dropped.
                if crowd_owned:
                    continue
                pt = point(s['pos'], 'derived', 'sector:' + s['sector'] + '#' + s['gid'])
                pt['spot_kind'] = kind
                pt['spot_ref'] = seat_ref
                pt['duty'] = 'off'
                pt['_inside'] = is_inside
                seats.append(pt)
            if kind not in POST_KINDS:
                continue
            pt = point(s['pos'], 'derived', 'sector:' + s['sector'] + '#' + s['gid'])
            pt['spot_kind'] = kind
            pt['spot_ref'] = seat_ref
            pt['duty'] = spot_duty(kind)
            pt['_inside'] = is_inside
            add_tier2(pt)

        # Breach doors: prefer catalogue doors (venue's own prefab) first; only fall
        # back to registry doors near the venue's floor elevation AND close to an
        # inside venue spot so adjacent buildings (No-Tell Motel above Kabuki
        # Container Yard) cannot hijack the entrance (QC #3).
        inside_pts = [p['pos'] for p in tier1_posts if p['_inside']] + [s['pos'] for s, is_in in local if is_in]
        cat_ds = [(d['pos'], 'catalogue:' + str(d.get('ref')))
                  for d in cat.get('devices', [])
                  if d.get('pos') and 'door' in str(d.get('controller', '')).lower() and inside(d['pos'])]
        if cat_ds:
            ds = cat_ds
        else:
            reg_ds_near = [
                (p, 'registry:' + id) for p, id in doors
                if inside(p) and abs(p[2] - center[2]) <= 6.0
                and (not inside_pts or min(distance(p, ip) for ip in inside_pts) <= 18.0)
            ]
            ds = reg_ds_near or [(p, 'registry:' + id) for p, id in doors
                                 if inside(p) and abs(p[2] - center[2]) <= 6.0]
            if not ds:
                ds = [(p, 'registry:' + id) for p, id in doors if inside(p)]
        ds.sort(key=lambda x: (-distance(x[0], center), x[1]))
        breaches = [point(p, 'derived', s) for p, s in ds[:2]]
        if not breaches:
            breaches = [point([center[0]+radius, center[1], center[2]], 'generated', 'area boundary')]
        if override.get('breaches'):
            breaches = [point(b['pos'], 'derived', b['source']) for b in override['breaches']]
        breach = breaches[0]['pos']
        breach_points = [b['pos'] for b in breaches]

        # Strict 3-tier assembly up to cap (D2): keep ALL Tier 1 vanilla combat posts
        # first, then fill remaining capacity from Tier 2 derived civilian spots
        # (inside venue first, then breach-adjacent outside). Tier 3 generated posts
        # are added below ONLY when Tier 1 + Tier 2 < minimum.
        cap = POST_CAP_FACTOR * MAXIMUM[item['size']]
        tier1_inside = [p for p in tier1_posts if p['_inside']]
        tier1_outside = [p for p in tier1_posts if not p['_inside']]
        tier2_inside = [p for p in tier2_posts if p['_inside']]
        inside_spot_pos = [s['pos'] for s, is_inside in local if is_inside]
        use_inside = (len(tier1_inside) + len(inside_spot_pos)) >= minimum
        fell_back = not use_inside

        kept_t1 = spread(tier1_inside + tier1_outside, breach, cap)
        rem_cap = max(0, cap - len(kept_t1))
        if use_inside:
            # Keep Tier 2 strictly inside the venue's own prefab tree when the
            # venue already meets capacity so neighboring buildings' workspots
            # never spill into this node's garrison posts.
            kept_t2 = spread(tier2_inside, breach, rem_cap)
        else:
            # Always exhaust inside-venue Tier 2 spots FIRST, then top up only
            # the remaining deficit to `minimum` from the nearest same-floor
            # outside spots instead of flooding with neighbor-building spots.
            inside_kept = spread(tier2_inside, breach, rem_cap)
            need_out = max(0, min(rem_cap - len(inside_kept), minimum - len(kept_t1) - len(inside_kept)))
            if need_out > 0:
                t2_outside = [p for p in tier2_posts if not p['_inside']]
                same_floor_out = [p for p in t2_outside if abs(p['pos'][2] - center[2]) <= 4.0]
                out_pool = same_floor_out if len(same_floor_out) >= need_out else t2_outside
                out_pool.sort(key=lambda p: (distance(p['pos'], center), p['pos']))
                outside_kept = out_pool[:need_out]
            else:
                outside_kept = []
            kept_t2 = inside_kept + outside_kept
        posts = kept_t1 + kept_t2
        candidates = tier1_posts + tier2_posts
        boss = boss_seats.get(ident)
        if boss is not None and not boss.get('spot_ref'):
            # Lore boss seat came from an unloaded quest sector; snap to the
            # nearest loaded same-floor inside-venue seatable workspot so the
            # boss actually sits via AIUseWorkspotCommand (C8).
            bp = boss['pos']
            nearby_boss_spots = []
            for s, is_in in local:
                if not is_in or not s.get('path') or near_static(s['pos']):
                    continue
                if distance(s['pos'], bp) > 15.0 or abs(s['pos'][2] - bp[2]) > 3.0:
                    continue
                kind = spot_kind(s)
                if kind not in POST_KINDS:
                    continue
                rank = 0 if kind in ('sit', 'work') else (1 if kind in ('bar', 'lean', 'drink', 'smoke') else 2)
                nearby_boss_spots.append((rank, distance(s['pos'], bp), abs(s['pos'][2] - bp[2]), s))
            if nearby_boss_spots:
                nearby_boss_spots.sort(key=lambda x: (x[0], x[1], x[2], x[3]['pos']))
                best_s = nearby_boss_spots[0][3]
                boss = dict(boss)
                boss['pos'] = [round(float(x), 2) for x in best_s['pos']]
                boss['spot_ref'] = best_s['path']
        if boss is None:
            boss_candidates = [c for c in cat_communities if any(w in (' '.join(str(c.get(k, '')) for k in ('entry','record')).lower()) for w in ('boss','lieutenant','miniboss'))]
            if boss_candidates:
                c = boss_candidates[0]
                bspot = find_spot(c['spot_pos'], local_all)
                boss = point(c['spot_pos'], 'vanilla', 'community:' + str(c.get('ref')) + '/' + str(c.get('entry')))
                if bspot is not None and spot_sector_loaded(bspot, loaded_prefabs) and bspot.get('path'):
                    boss['spot_ref'] = bspot['path']
            # E-SYS-9.1: a generated boss takes a seat outside the venue's own
            # tree only within 6 m of the floor most of its posts stand on (the
            # median post height; the area centre can be the street above).
            # The venue's own seats always win: Empathy's fallback used to take
            # the neighbouring DLC6 apartment reception because it was the
            # farthest work spot, not because it was in the club.
            elif seats:
                inside_seats = [x for x in seats if x.get('_inside')]
                if inside_seats:
                    floor_seats = inside_seats
                elif posts:
                    floor_seats = [x for x in seats
                                   if abs(float(x['pos'][2]) - median_post_z(posts)) <= 6.0]
                else:
                    floor_seats = list(seats)
                if floor_seats:
                    s = max(floor_seats, key=lambda x: (x['spot_kind'] == 'work', distance(x['pos'], breach), x['pos']))
                    boss = point(s['pos'], 'derived', 'deepest ' + s['spot_kind'] + ' spot ' + s['source'])
                    if s.get('spot_ref'):
                        boss['spot_ref'] = s['spot_ref']
                elif posts:
                    boss = point(max(posts, key=lambda x: distance(x['pos'], breach))['pos'], 'generated', 'farthest post')
                else:
                    boss = point([center[0], center[1], center[2]], 'generated', 'area centre')
            elif posts:
                boss = point(max(posts, key=lambda x: distance(x['pos'], breach))['pos'], 'generated', 'farthest post')
            else:
                boss = point([center[0], center[1], center[2]], 'generated', 'area centre')
        staging = staging_near(roads, breach, center, radius)
        if staging is None:
            dx, dy = breach[0]-center[0], breach[1]-center[1]; length = math.hypot(dx,dy) or 1
            staging = point([breach[0]+45*dx/length, breach[1]+45*dy/length, breach[2]], 'generated', 'breach direction')
        # Capacity keeps the pre-L9 patrol slot: a node with a same-floor
        # pair is not short of a patrol. Routes are counted after the fill.
        def patrol_bonus(rows):
            same = [p for p in rows if abs(p['pos'][2]-rows[0]['pos'][2]) <= 3] if rows else []
            return 1 if len(same) >= 2 else 0
        deficit = max(0, minimum - (len(posts) + patrol_bonus(posts)))
        if deficit:
            if use_inside:
                marks = [dict(s, inside=is_inside) for s, is_inside in local]
                added = fill_ring(posts, deficit, center, radius, breach,
                                  [m for m in marks if m['inside']], marks)
            else:
                added = fill_ring(posts, deficit, center, radius, breach,
                                  [s for s, _x in local])
            posts.extend(added)
            if use_inside and len(added) < deficit:
                # The inside ring could not reach the headcount: this tree is
                # too sparse to house the garrison, so fall back (L18.2),
                # still keeping ALL Tier 1 posts before any Tier 2 post (D2).
                use_inside = False
                fell_back = True
                posts = kept_t1 + spread(tier2_posts, breach, max(0, cap - len(kept_t1)))
                deficit = max(0, minimum - (len(posts) + patrol_bonus(posts)))
                if deficit:
                    posts.extend(fill_ring(posts, deficit, center, radius, breach,
                                           [s for s, _x in local]))
        # L18.4: generated routes chain real (non-ring-fill) navmesh-proven posts
        # only (on-duty first, falling back to real inside posts when a venue's
        # real spots are mostly off-duty, e.g. No-Tell Motel); vanilla splines
        # count only under the venue's own prefab tree.
        real_posts = [p for p in posts if p.get('confidence') != 'generated']
        on_duty = [p for p in real_posts if p.get('duty', 'on') == 'on']
        route_pool = [p for p in on_duty if p.get('_inside')] if use_inside else on_duty
        if len(route_pool) < 2:
            floor_real = [p for p in real_posts if (not use_inside or p.get('_inside'))]
            route_pool = floor_real if len(floor_real) >= 2 else real_posts
        vanilla_all = vanilla_nodes.get(ident, [])
        if override:
            vanilla_all = [s for s in vanilla_all
                           if all(override_z_ok(override, p[2]) for p in s.get('points') or [])]
        vanilla = vanilla_all
        if use_inside:
            vanilla = [s for s in vanilla_all if inside_venue(s.get('ref'), venue, prefabs)]
        routes = merge_routes(ident, item['size'], route_pool, center, radius, boss['pos'], breaches,
                              vanilla, authored.get(ident, []), targets.get(ident))
        slots = len(posts) + len(routes)
        # A route the pool could not chain leaves a slot short; fill it with
        # generated guard posts (L5), inside the venue first (L18.5).
        if slots < minimum:
            need = minimum - slots
            if use_inside:
                marks = [dict(s, inside=is_inside) for s, is_inside in local]
                posts.extend(fill_ring(posts, need, center, radius, breach,
                                       [m for m in marks if m['inside']], marks))
            else:
                posts.extend(fill_ring(posts, need, center, radius, breach,
                                       [s for s, _x in local]))
            slots = len(posts) + len(routes)
        deficit = max(0, minimum - slots)
        waypoints = [point(p['pos'], 'generated', 'guard post') for p in sorted(posts, key=lambda p: distance(p['pos'], breach)+distance(p['pos'], boss['pos']))[:3]]
        # E-SYS-10 (S18): lift links name real floors, and a node whose
        # defended floor is cut off from street level is entered by its lift.
        links, rerouted = lift_links_and_entry(
            lifts, bad_lifts, bad_floors, device_by_id, center, radius,
            staging['pos'], posts, roads)
        if rerouted is not None:
            entrance = rerouted['entrance']
            # Arasaka's lobby cab floor is 7.4 m above the plaza ring. The
            # entrance point is the street approach, not the cab: a raid stages
            # at road grade and walks the stairs to the lift.
            road_z = road_grade_near(roads, entrance['pos'], center, radius)
            if road_z is not None and abs(entrance['pos'][2] - road_z) > STAGING_LEVEL_BAND_M:
                entrance['pos'][2] = round(road_z, 2)
                entrance['source'] += ' street approach'
            breaches = [entrance] + breaches
            waypoints = [rerouted['exit']] + waypoints
            restaged = staging_near(roads, entrance['pos'], center, radius)
            if restaged is not None:
                staging = restaged
            else:
                dx, dy = entrance['pos'][0]-center[0], entrance['pos'][1]-center[1]
                length = math.hypot(dx, dy) or 1
                staging = point([entrance['pos'][0]+45*dx/length,
                                 entrance['pos'][1]+45*dy/length,
                                 entrance['pos'][2]], 'generated', 'lift entrance direction')
        post_rows = []
        unresolved = 0
        for p in posts:
            row = {k: v for k, v in p.items() if k != '_inside'}
            if row.get('spot_ref') is None:
                row.pop('spot_ref', None)
                if row.get('confidence') == 'vanilla':
                    unresolved += 1
            post_rows.append(row)
        stats['unresolved_spot_ref'] += unresolved
        if fell_back:
            stats['fallbacks'].append(ident)
        stats['nodes'].append({
            'id': ident, 'posts': len(post_rows),
            'inside': sum(1 for p in posts if p.get('_inside')),
            'off_duty': sum(1 for p in post_rows if p.get('duty') == 'off'),
            'fallback': fell_back, 'routes': len(routes),
            'route_conf': {k: sum(1 for r in routes if r['confidence'] == k)
                           for k in ('vanilla', 'authored', 'generated')},
            'route_kinds': {k: sum(1 for r in routes if r['kind'] == k)
                            for k in ROUTE_KINDS},
            'vanilla_total': len(vanilla_all),
            'vanilla_outside_tree': len(vanilla_all) - len(vanilla),
            'unresolved_spot_ref': unresolved,
            'capacity_ok': deficit == 0, 'deficit': deficit,
        })
        output.append({'id': ident, 'catalogue_venue': venue, 'area': {'pos': [round(x,2) for x in center], 'radius': radius}, 'guard_posts': post_rows, 'boss_seat': boss, 'patrol_splines': routes, 'breach_points': breaches, 'staging': staging, 'interior_waypoints': waypoints, 'lift_links': links, 'capacity': {'slots': slots, 'minimum': minimum, 'capacity_ok': deficit == 0, 'deficit': deficit}})
    return ({'generated_by': 'tools/extract-node-anchors.py', 'nodes': output},
            vanilla_doc, vanilla_kept, vanilla_dropped, stats)

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--report', type=Path, help='write the per-node anchor report here')
    args = parser.parse_args()
    data, vanilla_doc, vanilla_kept, vanilla_dropped, stats = build()
    compact = lambda value: json.dumps(value, separators=(',', ':'), ensure_ascii=False)
    result = ('{"generated_by":' + compact(data['generated_by']) + ',\n"nodes":[\n'
              + ',\n'.join(compact(node) for node in data['nodes']) + '\n]}\n')
    vanilla_result = compact({'generated_by': vanilla_doc.get('generated_by'),
                              'splines': vanilla_kept, 'dropped': vanilla_dropped}) + '\n'
    if args.check:
        if not OUTPUT.exists() or OUTPUT.read_text() != result:
            raise SystemExit('node anchors are out of date')
        if not VANILLA.exists() or VANILLA.read_text() != vanilla_result:
            raise SystemExit('vanilla patrol split is out of date')
        print('node anchors are up to date')
    else:
        OUTPUT.parent.mkdir(parents=True, exist_ok=True); OUTPUT.write_text(result)
        VANILLA.write_text(vanilla_result)
        print('wrote', OUTPUT, 'and', VANILLA)
    off = sum(n['off_duty'] for n in stats['nodes'])
    print('posts=%d inside=%d off_duty=%d unresolved_spot_ref=%d fallbacks=%d'
          % (sum(n['posts'] for n in stats['nodes']), sum(n['inside'] for n in stats['nodes']),
             off, stats['unresolved_spot_ref'], len(stats['fallbacks'])))
    if stats['fallbacks']:
        print('fallback (radius rule): ' + ' '.join(sorted(stats['fallbacks'])))
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(stats, indent=1) + '\n')

if __name__ == '__main__': main()
