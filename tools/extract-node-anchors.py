#!/usr/bin/env python3
"""Node anchor candidates for the dynamic garrison, from local research extracts.

Anchors are candidates with a confidence label (vanilla, derived, generated),
not proven placements: the garrison spike and the sweep validate them in game
(docs/design/node-garrison-and-assault.md section 5). Sector AI spots come
from the mine-venues.py index and are typed by their workspot file
(spot_kind). Only guard and idle_stand spots become guard posts; sit and work
spots are boss-seat candidates.

Patrol routes follow lead decision L9: vanilla worldPatrolSplineNode routes
(data/territory/vanilla_patrols.json) first, then authored routes
(data/territory/patrol_routes.json), then generated nearest-neighbour chains
until the node's route target is met. Vanilla splines are named-filtered to
ground guard walks, and each node keeps at most its route target (L9, A5b).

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
ALIASES = {'loc_q303_paradise': 'loc_q304_combat_tower',
           'loc_sts_wat_kab_07': 'loc_sts_wat_kab_07_casino_bar'}
NODE_ALIASES = {venue: ident for ident, venue in ALIASES.items()}
MINIMUM = {'small': 6, 'medium': 11, 'large': 21, 'very_large': 31}
MAXIMUM = {'small': 10, 'medium': 20, 'large': 30, 'very_large': 40}
POST_CAP_FACTOR = 3  # keep at most 3x the size's maximum headcount
# Size table, docs/design/node-garrison-and-assault.md section 1: middle of
# the headcount range times the patrol share is the node's patrol units.
HEADCOUNT_MID = {'small': 8.0, 'medium': 15.5, 'large': 25.5, 'very_large': 35.5}
PATROL_SHARE = {'small': 0.25, 'medium': 0.35, 'large': 0.40, 'very_large': 0.50}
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
# Workspot file words -> spot_kind, first match wins (order matters: a
# "sit_..._tablet" spot is a seat, a "stand_..._smoke" spot an idle post).
SPOT_KINDS = (
    ('civilian', ('dance', 'drink', 'eat', 'lying', 'sleep', 'beg', 'pray', 'crowd', 'shower', 'toilet', 'sex', 'stripper', 'kid', 'child')),
    ('sit', ('sit', 'bench', 'stool', 'couch', 'chair', 'sofa', 'squat')),
    ('guard', ('guard', 'patrol', 'lookout', 'aim', 'sentry', 'security', 'rifle', 'gun', 'bouncer', 'watch')),
    ('work', ('tablet', 'welder', 'weld', 'terminal', 'computer', 'inspect', 'repair', 'laptop', 'keyboard', 'desk', 'scan', 'mechanic', 'crate', 'box')),
    ('idle_stand', ('stand', 'lean', 'wall', 'smoke', 'cigarette', 'phone', 'arms_crossed', 'idle', 'wait')),
)

def read(path):
    return json.loads(path.read_text())

def distance(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])

def point(pos, confidence, source):
    return {'pos': [round(float(x), 2) for x in pos], 'confidence': confidence, 'source': source}

def spot_kind(row):
    name = (Path(str(row.get('workspot') or '').replace('\\', '/')).stem or str(row.get('debug') or '')).lower()
    if not name:
        return 'unknown'
    for kind, words in SPOT_KINDS:
        if any(w in name for w in words):
            return kind
    return 'unknown'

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

def fill_ring(posts, count, center, radius, breach, spots):
    """Generated guard posts on rings around the area centre, spread evenly
    from the bearing opposite the main breach point, then on a tighter and a
    wider ring if the 2 m spacing rule rejects a point (L5)."""
    start = math.atan2(center[1] - breach[1], center[0] - breach[0])
    added = []
    def z_at(p):
        if not spots:
            return center[2]
        near = sorted(spots, key=lambda s: (distance(p, s['pos']), s['pos']))[:3]
        zs = sorted(float(s['pos'][2]) for s in near)
        mid = len(zs) // 2
        return zs[mid] if len(zs) % 2 else (zs[mid-1] + zs[mid]) / 2
    for factor in (0.5, 0.35, 0.65):
        need = count - len(added)
        if need <= 0:
            break
        for i in range(need):
            angle = start + 2 * math.pi * i / need
            x = center[0] + radius * factor * math.cos(angle)
            y = center[1] + radius * factor * math.sin(angle)
            cand = point([x, y, z_at([x, y])], 'generated', 'deficit fill ring ' + str(factor))
            cand['spot_kind'] = 'guard'
            if all(math.dist(cand['pos'], q['pos']) >= 2.0 for q in posts + added):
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

def vanilla_routes(splines, center, radius, boss, breaches):
    out = []
    for spline in splines:
        points = [route_point(p) for p in spline['points']]
        out.append({'id': None,
                    'kind': classify_kind(points, center, radius, boss, breaches),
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

def generated_routes(posts, need, breaches, covered_zs):
    """Nearest-neighbour chains on one floor at a time (L9): 4-15 m between
    points, at most 6 points, legs at most 40 m. Posts are not reused while a
    floor still has two fresh ones."""
    if need <= 0:
        return []
    groups = [(z, ps) for z, ps in floor_groups(posts) if len(ps) >= 2]
    if not groups:
        return []
    breach_points = [b['pos'] for b in breaches]
    key = lambda p: tuple(round(x, 2) for x in p['pos'])
    def near_breach(p):
        return any(distance(p['pos'], b) <= 25 for b in breach_points)
    used, seen, out = set(), set(), []
    order = sorted(groups, key=lambda g: (any(abs(g[0] - z) <= 3 for z in covered_zs), g[0]))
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
            kind = 'perimeter' if all(near_breach(p) for p in seq) else 'interior'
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

def merge_routes(ident, size, posts, center, radius, boss, breaches,
                 vanilla, authored, target):
    """At most `target` routes (L9, A5b): authored, then ranked vanilla
    spread apart, then generated for the rest."""
    floors = len([g for g in floor_groups(posts) if len(g[1]) >= 2])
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
    if need > 0 and not vanilla_covers_posts(posts, chosen_vanilla):
        covered_zs = [p[2] for r in chosen_vanilla + chosen_authored for p in r['points']]
        generated = generated_routes(posts, need, breaches, covered_zs)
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

def boss_seat_choices(items, areas, communities, actors, spots_by_gid):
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
        inside = [c for c in spot_candidates(record, boss.get('name'), communities, actors, spots_by_gid)
                  if inside_zones(c['spot']['pos'], zones)]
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

def build():
    items = [x for x in read(ROOT / 'data/venues/classification.json')['items'] if x['bucket'] == 'node']
    node_ids = {x['id'] for x in items}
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
    areas = {}
    for item in items:
        ident = item['id']; venue = ALIASES.get(ident, ident)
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
        areas[ident] = (cat, center, radius, zones)
    vanilla_nodes = vanilla_by_node(vanilla_kept, {ident: zones for ident, (_c, _x, _r, zones) in areas.items()})
    boss_choices = boss_seat_choices(items, areas, communities, actors, spots_by_gid)
    gid_refs = ref_paths({str(c['spot'].get('gid')) for c in boss_choices.values()})
    boss_seats = {ident: seat_doc(cand, gid_refs.get(str(cand['spot'].get('gid'))))
                  for ident, cand in boss_choices.items()}
    output = []
    for item in sorted(items, key=lambda x: x['id']):
        ident = item['id']; venue = ALIASES.get(ident, ident)
        cat, center, radius, zones = areas[ident]
        def inside(p): return any(distance(p, c) <= r and abs(p[2] - c[2]) <= 35 for c, r in zones)
        communities = [x for x in cat.get('communities', []) if x.get('spot_pos') and inside(x['spot_pos'])]
        local_spots = [x for x in spots if inside(x['pos'])]
        posts = []
        for c in communities:
            name = ' '.join(str(c.get(k, '')) for k in ('entry', 'record', 'role')).lower()
            if 'guard' in name or 'security' in name:
                posts.append(point(c['spot_pos'], 'vanilla', 'community:' + str(c.get('ref')) + '/' + str(c.get('entry'))))
        for p in posts: p['spot_kind'] = 'guard'
        seats = []
        for s in local_spots:
            kind = spot_kind(s)
            pt = point(s['pos'], 'vanilla', 'sector:' + s['sector'] + '#' + s['gid'])
            pt['spot_kind'] = kind
            if kind in ('guard', 'idle_stand'):
                posts.append(pt)
            elif kind in ('sit', 'work'):
                seats.append(pt)
        unique = {}
        for p in posts: unique.setdefault(tuple(p['pos']), p)
        posts = list(unique.values())
        if not posts:
            for i in range(6):
                angle = 2 * math.pi * i / 6
                posts.append(point([center[0] + radius*.5*math.cos(angle), center[1] + radius*.5*math.sin(angle), center[2]], 'generated', 'ring'))
        ds = [(p, 'registry:' + id) for p, id in doors if inside(p)]
        ds += [(d['pos'], 'catalogue:' + str(d.get('ref'))) for d in cat.get('devices', []) if d.get('pos') and 'door' in str(d.get('controller', '')).lower() and inside(d['pos'])]
        ds.sort(key=lambda x: (-distance(x[0], center), x[1]))
        breaches = [point(p, 'derived', s) for p, s in ds[:2]]
        if not breaches:
            breaches = [point([center[0]+radius, center[1], center[2]], 'generated', 'area boundary')]
        breach = breaches[0]['pos']
        posts = spread(posts, breach, POST_CAP_FACTOR * MAXIMUM[item['size']])
        boss = boss_seats.get(ident)
        if boss is None:
            boss_candidates = [c for c in communities if any(w in (' '.join(str(c.get(k, '')) for k in ('entry','record')).lower()) for w in ('boss','lieutenant','miniboss'))]
            if boss_candidates:
                c = boss_candidates[0]; boss = point(c['spot_pos'], 'vanilla', 'community:' + str(c.get('ref')) + '/' + str(c.get('entry')))
            elif seats:
                s = max(seats, key=lambda x: (x['spot_kind'] == 'work', distance(x['pos'], breach), x['pos']))
                boss = point(s['pos'], 'derived', 'deepest ' + s['spot_kind'] + ' spot ' + s['source'])
            else:
                boss = point(max(posts, key=lambda x: distance(x['pos'], breach))['pos'], 'generated', 'farthest post')
        candidates = [r for r in roads if 35 <= distance(r[2:5], breach) <= 60 and distance(r[2:5], center) > radius]
        if candidates:
            road = min(candidates, key=lambda r: (abs(distance(r[2:5], breach)-45), r[0])); staging = point(road[2:5], 'derived', 'road:' + str(road[0]))
        else:
            dx, dy = breach[0]-center[0], breach[1]-center[1]; length = math.hypot(dx,dy) or 1
            staging = point([breach[0]+45*dx/length, breach[1]+45*dy/length, breach[2]], 'generated', 'breach direction')
        same = [p for p in posts if abs(p['pos'][2]-posts[0]['pos'][2]) <= 3]
        waypoints = [point(p['pos'], 'generated', 'guard post') for p in sorted(posts, key=lambda p: distance(p['pos'], breach)+distance(p['pos'], boss['pos']))[:3]]
        # Capacity keeps the pre-L9 patrol slot: a node with a same-floor
        # pair is not short of a patrol. Routes are counted after the fill.
        minimum = MINIMUM[item['size']]
        deficit = max(0, minimum - (len(posts) + (1 if len(same) >= 2 else 0)))
        if deficit:
            posts.extend(fill_ring(posts, deficit, center, radius, breach, local_spots))
        routes = merge_routes(ident, item['size'], posts, center, radius, boss['pos'], breaches,
                              vanilla_nodes.get(ident, []), authored.get(ident, []), targets.get(ident))
        slots = len(posts) + len(routes)
        deficit = max(0, minimum - slots)
        links = []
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
                floors.append({'index': floor['index'], 'z': round(float(pos['Z']), 2)})
            if lift.get('pos'):
                positions.append(lift['pos'])
            if len(floors) < 2 or not any(distance(p, center) <= radius for p in positions):
                continue
            floors.sort(key=lambda f: f['index'])
            ground = min(floors, key=lambda f: (abs(f['z'] - breach[2]), f['index']))
            target = min(floors, key=lambda f: (abs(f['z'] - boss['pos'][2]), f['index']))
            links.append({'id': car_id, 'floors': floors, 'ground_floor_idx': ground['index'],
                          'target_floor_idx': target['index'], 'cab_capacity': 4,
                          'confidence': 'derived', 'source': 'lift audit and device registry'})
        links.sort(key=lambda link: link['id'])
        output.append({'id': ident, 'catalogue_venue': venue, 'area': {'pos': [round(x,2) for x in center], 'radius': radius}, 'guard_posts': posts, 'boss_seat': boss, 'patrol_splines': routes, 'breach_points': breaches, 'staging': staging, 'interior_waypoints': waypoints, 'lift_links': links, 'capacity': {'slots': slots, 'minimum': MINIMUM[item['size']], 'capacity_ok': deficit == 0, 'deficit': deficit}})
    return ({'generated_by': 'tools/extract-node-anchors.py', 'nodes': output},
            vanilla_doc, vanilla_kept, vanilla_dropped)

def main():
    parser = argparse.ArgumentParser(); parser.add_argument('--check', action='store_true'); args = parser.parse_args()
    data, vanilla_doc, vanilla_kept, vanilla_dropped = build()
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

if __name__ == '__main__': main()
