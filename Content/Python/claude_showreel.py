"""Scripted cinematic showreel for visual before/after reviews (editor-side Python, driven over MCP).

Unlike claude_recorder (which follows the gameplay camera), this flies a CameraActor through a FIXED
shot list keyed on PIE time, so two recordings made before and after a rendering change frame the
same things at the same moments and can be compared side by side. The camera carries a copy of the
human pawn's own follow-camera post-process (PP_Underwater blendable + the underwater grade) and
weights it in whenever the lens is under the water plane, exactly like
ASnorkelerCharacter::UpdateCamera does for the player.

    import claude_showreel as SR
    SR.start('before', match='3v3', seed=7)   # frames -> Saved/Screenshots/WindowsEditor/before_0000.png ...
    SR.status(); SR.stop()
    SR.still('probe', (2000, 900, -150), (0, 10, 0))  # one frame from a fixed pose

Encode with ffmpeg:  ffmpeg -framerate 30 -i before_%04d.png -c:v libx264 -pix_fmt yuv420p -crf 18 before.mp4
"""
import math
import os

import unreal

WATER_Z = -10.0

# Each shot: (seconds, [(t0, loc, rot_or_target)], mode). Keys interpolate with smoothstep; a key's
# third element is either a Rotator tuple (pitch, yaw, roll) or the string 'puck' (look at the puck).
# Coordinates follow CLAUDE.md: pool X 0..5000, Y 0..2500, water Z -10, floor Z -300, court
# X 1250..3750 / Y 500..2000. The sun shines toward yaw 35, so yaw ~215 looks up-sun (glitter).
SHOTS = [
    # 1. Establishing, down-sun from the south-west deck corner: the whole court through the surface.
    ('deck_overview', 4.5, [(0.0, (650, -520, 420), (-24, 40, 0)),
                            (4.5, (1250, -560, 360), (-22, 55, 0))]),
    # 2. Low over the water looking up-sun: sky reflection, glitter, far deck.
    ('upsun_glitter', 4.0, [(0.0, (3900, 2250, 70), (-6, 208, 0)),
                            (4.0, (3500, 2300, 45), (-5, 222, 0))]),
    # 3. Through the waterline next to the play.
    ('waterline', 4.0, [(0.0, (1900, 820, 70), (-12, 20, 0)),
                        (1.2, (1900, 820, 20), (-10, 20, 0)),
                        (2.4, (1920, 830, -60), (-4, 22, 0)),
                        (4.0, (1960, 850, -140), (0, 25, 0))]),
    # 4. Underwater, chasing the puck from behind and above.
    ('underwater_track', 6.5, 'track'),
    # 5. On the bottom at the west goal, looking the length of the court, then tilting up to the surface.
    ('bottom_long', 5.0, [(0.0, (1330, 1250, -255), (4, 0, 0)),
                          (2.6, (1420, 1250, -250), (6, 0, 0)),
                          (5.0, (1480, 1250, -245), (48, 10, 0))]),
]

# Player close-ups (reel='players'): each shot orbits the swimmer nearest the puck when the shot
# starts (not the human, not a referee), in that swimmer's own heading frame, so the framing is the
# same from one recording to the next even though the bots' play is not. az = azimuth from the
# swimmer's facing (0 = in front, 90 = its right side, 180 = behind), el = elevation, aim = 'body'
# (capsule centre), 'head' (HeadGear) or 'feet' (80 cm behind the capsule centre, at the fins).
SHOTS_PLAYERS = [
    ('orbit_side', 6.0, {'dist': 185.0, 'az': (55.0, 140.0), 'el': (14.0, 10.0), 'aim': 'body'}),
    ('fins', 4.0, {'dist': 150.0, 'az': (205.0, 165.0), 'el': (20.0, 14.0), 'aim': 'feet'}),
    ('face', 4.5, {'dist': 90.0, 'az': (35.0, -25.0), 'el': (6.0, 10.0), 'aim': 'head'}),
    ('top', 3.5, {'dist': 230.0, 'az': (100.0, 60.0), 'el': (55.0, 45.0), 'aim': 'body'}),
]
# Deck and surroundings (reel='deck'): per venue, a high wide from the south-east corner and an
# eye-level dolly along the north deck. SHOT_VENUE switches the venue (console `Venue ...`) as each
# shot starts; the reel ends back on OUTDOOR, the default.
SHOTS_DECK = []
SHOT_VENUE = {}
for _v in ('outdoor', 'indoor', 'beach'):
    SHOTS_DECK += [
        ('%s_wide' % _v, 4.0, [(0.0, (5950, -1250, 880), (-17, 138, 0)),
                               (4.0, (5750, -1350, 820), (-16, 146, 0))]),
        ('%s_deck' % _v, 4.0, [(0.0, (5520, 2560, 175), (-4, 172, 0)),
                               (4.0, (4700, 2520, 175), (-5, 178, 0))]),
    ]
    SHOT_VENUE['%s_wide' % _v] = _v
REELS = {'pool': SHOTS, 'players': SHOTS_PLAYERS, 'deck': SHOTS_DECK}


def _smooth(x):
    x = max(0.0, min(1.0, x))
    return x * x * (3.0 - 2.0 * x)


def _lerp(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(len(a)))


def _lerp_rot(a, b, t):
    out = []
    for i in range(3):
        d = (b[i] - a[i] + 180.0) % 360.0 - 180.0
        out.append(a[i] + d * t)
    return tuple(out)


def _look_rot(frm, to):
    dx, dy, dz = to[0] - frm[0], to[1] - frm[1], to[2] - frm[2]
    yaw = math.degrees(math.atan2(dy, dx))
    pitch = math.degrees(math.atan2(dz, math.hypot(dx, dy)))
    return (pitch, yaw, 0.0)


_S = {}


def _world():
    return unreal.UnrealEditorSubsystem().get_game_world()


def _actors(cls):
    w = _world()
    return [a for a in unreal.ObjectIterator(cls) if a.get_world() == w and 'Default__' not in a.get_name()]


def _human():
    for a in _actors(unreal.SnorkelerCharacter):
        if not a.get_editor_property('ai_pawn') and not a.get_editor_property('referee'):
            return a
    return None


def _puck():
    p = _actors(unreal.PuckActor)
    return p[0] if p else None


def _shots():
    return _S.get('shots', SHOTS)


def total_seconds():
    return sum(s[1] for s in _shots())


def _shot_at(t):
    acc = 0.0
    shots = _shots()
    for name, dur, keys in shots:
        if t < acc + dur:
            return name, t - acc, dur, keys
        acc += dur
    name, dur, keys = shots[-1][0], shots[-1][1], shots[-1][2]
    return name, dur, dur, keys


def _pick_subject():
    """The swimmer nearest the puck (bots only: not the human, a referee or a spectator)."""
    puck = _S.get('puck')
    pl = puck.get_actor_location() if puck else unreal.Vector(2500, 1250, -298)
    best, bd = None, 1e18
    for a in _actors(unreal.SnorkelerCharacter):
        if not a.get_editor_property('ai_pawn') or a.get_editor_property('referee') or a.get_editor_property('spectator'):
            continue
        d = (a.get_actor_location() - pl).length()
        if d < bd:
            best, bd = a, d
    return best


def _orbit(name, lt, dur, spec):
    if _S.get('orbit_shot') != name:
        _S['orbit_shot'] = name
        _S['subject'] = _pick_subject()
        _S['orbit_aim'] = None
    a = _S.get('subject')
    if a is None:
        return name, (2500, 1250, -150), (0, 0, 0)
    f = _smooth(lt / max(dur, 1e-4))
    loc = a.get_actor_location()
    yaw_body = a.get_actor_rotation().yaw
    if spec['aim'] == 'head':
        h = a.get_editor_property('head_gear').get_world_location()
        aim = (h.x, h.y, h.z)
    elif spec['aim'] == 'feet':
        fw = a.get_actor_forward_vector()
        aim = (loc.x - fw.x * 80.0, loc.y - fw.y * 80.0, loc.z)
    else:
        aim = (loc.x, loc.y, loc.z)
    # the aim point is smoothed so the camera does not inherit the kick's jitter
    prev = _S.get('orbit_aim')
    aim = aim if prev is None else _lerp(prev, aim, 1.0 - math.exp(-_S['dt'] * 6.0))
    _S['orbit_aim'] = aim
    az = spec['az'][0] + (spec['az'][1] - spec['az'][0]) * f
    el = spec['el'][0] + (spec['el'][1] - spec['el'][0]) * f
    yaw = math.radians(yaw_body + az)
    ce = math.cos(math.radians(el))
    d = spec['dist']
    pos = (aim[0] + d * ce * math.cos(yaw), aim[1] + d * ce * math.sin(yaw), aim[2] + d * math.sin(math.radians(el)))
    return name, pos, _look_rot(pos, aim)


def _pose(t):
    name, lt, dur, keys = _shot_at(t)
    if isinstance(keys, dict):
        return _orbit(name, lt, dur, keys)
    if keys == 'track':
        puck = _S.get('puck')
        p = puck.get_actor_location() if puck else unreal.Vector(2500, 1250, -298)
        p = (p.x, p.y, p.z)
        # smooth follow: a point 420 cm behind the puck along -X/+Y diagonal, 150 cm above the floor
        want = (p[0] - 330, p[1] - 260, -150.0)
        prev = _S.get('track_pos')
        if prev is None or lt < 0.05:
            pos = want
            _S['track_look'] = p
        else:
            k = 1.0 - math.exp(-_S['dt'] * 2.0)
            pos = _lerp(prev, want, k)
            _S['track_look'] = _lerp(_S['track_look'], p, 1.0 - math.exp(-_S['dt'] * 4.0))
        _S['track_pos'] = pos
        return name, pos, _look_rot(pos, _S['track_look'])
    # keyframes
    if lt <= keys[0][0]:
        return name, keys[0][1], keys[0][2]
    for i in range(len(keys) - 1):
        a, b = keys[i], keys[i + 1]
        if lt <= b[0]:
            f = _smooth((lt - a[0]) / max(1e-4, b[0] - a[0]))
            return name, _lerp(a[1], b[1], f), _lerp_rot(a[2], b[2], f)
    return name, keys[-1][1], keys[-1][2]


def _spawn_camera():
    w = _world()
    # Python has no spawn-into-the-PIE-world call (EditorActorSubsystem spawns into the editor
    # world), so use the cheat manager's `summon`, then pick up the camera it made.
    before = set(a.get_name() for a in _actors(unreal.CameraActor))
    unreal.SystemLibrary.execute_console_command(w, 'EnableCheats')
    unreal.SystemLibrary.execute_console_command(w, 'summon /Script/Engine.CameraActor')
    new = [a for a in _actors(unreal.CameraActor) if a.get_name() not in before]
    if not new:
        raise RuntimeError('summon CameraActor failed (cheats disabled?)')
    cam = new[0]
    comp = cam.get_component_by_class(unreal.CameraComponent)
    comp.set_editor_property('constrain_aspect_ratio', False)
    comp.set_editor_property('field_of_view', 80.0)
    human = _human()
    if human is not None:
        src = human.get_editor_property('follow_camera')
        comp.set_editor_property('post_process_settings', src.get_editor_property('post_process_settings'))
    comp.set_editor_property('post_process_blend_weight', 0.0)
    return cam, comp


def _apply(t):
    name, loc, rot = _pose(t)
    if name != _S.get('last_shot'):
        _S['last_shot'] = name
        venue = SHOT_VENUE.get(name)
        if venue:
            unreal.SystemLibrary.execute_console_command(_S['world'], 'Venue %s' % venue)
    cam = _S['cam']
    cam.set_actor_location_and_rotation(unreal.Vector(*loc), unreal.Rotator(roll=rot[2], pitch=rot[0], yaw=rot[1]),
                                        False, True)
    under = loc[2] <= WATER_Z
    _S['comp'].set_editor_property('post_process_blend_weight', 1.0 if under else 0.0)
    return name


def start(prefix, fps=30, dilation=0.04, res=(1280, 720), match='3v3', seed=7, kickoff_wait=3.0, reel='pool'):
    """Restart a match (fixed skill seed), then record the SHOTS list. match=None keeps the current game."""
    stop()
    w = _world()
    if w is None:
        return 'PIE is not running'
    gm = unreal.GameplayStatics.get_game_mode(w)
    if match:
        try:
            gm.set_editor_property('skill_seed', seed)
        except Exception:
            pass
        unreal.SystemLibrary.execute_console_command(w, 'PlayMode %s' % match)
    unreal.SystemLibrary.execute_console_command(w, 'snorkeler.HudHide 1')
    cam, comp = _spawn_camera()
    pc = unreal.GameplayStatics.get_player_controller(w, 0)
    pc.set_view_target_with_blend(cam, 0.0)
    t0 = unreal.GameplayStatics.get_time_seconds(w)
    _S.update(dict(shots=REELS[reel], prefix=prefix, fps=fps, dilation=dilation, res=res, cam=cam, comp=comp, pc=pc, world=w,
                   puck=_puck(), t0=t0 + kickoff_wait, next_t=0.0, frame=0, done=False, dt=1.0 / fps,
                   armed=False, last=None))
    _apply(0.0)
    _S['handle'] = unreal.register_slate_post_tick_callback(_tick)
    return 'showreel %s: %.1f s, %d frames' % (prefix, total_seconds(), int(total_seconds() * fps))


def _tick(dt):
    S = _S
    if not S or S.get('done'):
        return
    w = S['world']
    try:
        now = unreal.GameplayStatics.get_time_seconds(w)
    except Exception:
        stop()
        return
    t = now - S['t0']
    if not S['armed']:
        if t < 0.0:
            _apply(0.0)
            return
        S['armed'] = True
        S['orbit_shot'] = None   # pick the close-up subject from the play as it is now, not at kickoff
        unreal.GameplayStatics.set_global_time_dilation(w, S['dilation'])
    if t < S['next_t']:
        return
    # The camera is posed from the FRAME INDEX, not the sim clock: a slow screenshot tick can step
    # the sim past one frame interval, and the camera path must stay identical between recordings.
    i = S['frame']
    S['frame'] = i + 1
    S['next_t'] = (i + 1) / float(S['fps'])
    S['dt'] = 1.0 / S['fps']
    _apply(i / float(S['fps']))
    unreal.AutomationLibrary.take_high_res_screenshot(S['res'][0], S['res'][1], '%s_%04d' % (S['prefix'], i))
    if S['frame'] >= int(round(total_seconds() * S['fps'])):
        stop()


def stop():
    S = _S
    if not S:
        return 'idle'
    S['done'] = True
    h = S.pop('handle', None)
    if h is not None:
        try:
            unreal.unregister_slate_post_tick_callback(h)
        except Exception:
            pass
    n = S.get('frame', 0)
    if S.get('shots') is SHOTS_DECK and S.get('world') is not None:
        unreal.SystemLibrary.execute_console_command(S['world'], 'Venue outdoor')
    try:
        unreal.GameplayStatics.set_global_time_dilation(S['world'], 1.0)
        human = _human()
        if human is not None:
            S['pc'].set_view_target_with_blend(human, 0.0)
        S['cam'].destroy_actor()
    except Exception as e:
        unreal.log_warning('showreel stop: %r' % e)
    _S.clear()
    return 'stopped after %d frames' % n


def status():
    if not _S:
        return 'idle'
    return 'frame %d / %d' % (_S['frame'], int(total_seconds() * _S['fps']))


def still(name, loc, rot, res=(1280, 720)):
    """One screenshot from a fixed pose (pitch, yaw, roll); leaves the camera in place until stop()."""
    w = _world()
    if 'cam' not in _S:
        cam, comp = _spawn_camera()
        pc = unreal.GameplayStatics.get_player_controller(w, 0)
        pc.set_view_target_with_blend(cam, 0.0)
        _S.update(dict(cam=cam, comp=comp, pc=pc, world=w, frame=0))
    _S['cam'].set_actor_location_and_rotation(unreal.Vector(*loc), unreal.Rotator(roll=rot[2], pitch=rot[0], yaw=rot[1]),
                                              False, True)
    _S['comp'].set_editor_property('post_process_blend_weight', 1.0 if loc[2] <= WATER_Z else 0.0)
    unreal.AutomationLibrary.take_high_res_screenshot(res[0], res[1], name)
    return name
