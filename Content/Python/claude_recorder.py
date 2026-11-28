"""PIE recorder for Underwater Hockey validation clips (editor-side Python, driven over MCP).

start(prefix, seconds, fps, mode, dilation, script) registers a Slate post-tick callback that
  * gates on PIE world time (so global time dilation gives the renderer time per frame),
  * drives the human pawn from `script(t)` (Enhanced Input injection),
  * moves a follow camera when mode == 'ai' / 'side',
  * takes a high-res screenshot per sim frame and logs a sample row per frame.
stop() tears everything down. Frames land in Saved/Screenshots/WindowsEditor/.
"""
import unreal, csv, os, math, time

_S = {}


def _pie_world():
    return unreal.UnrealEditorSubsystem().get_game_world()


def _actors(cls):
    w = _pie_world()
    out = []
    for a in unreal.ObjectIterator(cls):
        if a.get_world() == w and 'Default__' not in a.get_name():
            out.append(a)
    return out


def _find_pawns():
    human = ai = None
    for a in _actors(unreal.SnorkelerCharacter):
        if a.get_editor_property('ai_pawn'):
            ai = a
        else:
            human = a
    return human, ai


def _find_puck():
    p = _actors(unreal.PuckActor)
    return p[0] if p else None


def _find_ai_ctrl():
    c = _actors(unreal.SnorkelerAIController)
    return c[0] if c else None


def _find_input(human):
    """Return (subsystem, {name: InputAction}) for the human's local player."""
    imc = None
    acts = {}
    for ia in unreal.ObjectIterator(unreal.InputAction):
        if ia.get_outer() == human:
            acts[ia.get_name()] = ia
    for m in unreal.ObjectIterator(unreal.InputMappingContext):
        if m.get_outer() == human:
            imc = m
    sub = None
    for s in unreal.ObjectIterator(unreal.EnhancedInputLocalPlayerSubsystem):
        try:
            if imc is not None and s.has_mapping_context(imc) is not None and 'Default__' not in s.get_name():
                sub = s
                break
        except Exception:
            pass
    return sub, acts


def _inject(sub, acts, name, vec):
    ia = acts.get(name)
    if sub is None or ia is None:
        return
    sub.inject_input_vector_for_action(ia, unreal.Vector(*vec), [], [])


def _use_pawn_camera(pawn):
    """Look through an AI pawn's own (normally dormant) third-person boom camera."""
    cam = pawn.get_editor_property('follow_camera')
    boom = pawn.get_editor_property('camera_boom')
    boom.set_component_tick_enabled(True)
    boom.set_editor_property('target_arm_length', 330.0)
    boom.set_editor_property('socket_offset', unreal.Vector(0.0, 0.0, 40.0))
    boom.set_editor_property('use_pawn_control_rotation', False)
    boom.set_editor_property('do_collision_test', False)
    boom.set_relative_rotation(unreal.Rotator(0.0, -12.0, 0.0), False, False)
    cam.set_editor_property('field_of_view', 85.0)
    mat = unreal.load_object(None, '/Game/Pool/Materials/PP_Underwater.PP_Underwater')
    if mat:
        pp = cam.get_editor_property('post_process_settings')
        pp.set_editor_property('weighted_blendables', unreal.WeightedBlendables([unreal.WeightedBlendable(1.0, mat)]))
        cam.set_editor_property('post_process_settings', pp)
    cam.set_active(True)
    return cam


def _update_pawn_camera(cam):
    z = cam.get_world_location().z
    cam.set_editor_property('post_process_blend_weight', 1.0 if z < -10.0 else 0.0)


def start(prefix, seconds=20.0, fps=30, mode='player', dilation=0.1, script=None, res=(1280, 720),
          cam_offset=(-260.0, 0.0, 110.0), cam_target_fwd=120.0, delay=0.0, setup=None, cam_pawn=None):
    stop()
    human, ai = _find_pawns()
    if human is None:
        return 'no human pawn'
    puck = _find_puck()
    aictrl = _find_ai_ctrl()
    sub, acts = _find_input(human)
    pc = unreal.GameplayStatics.get_player_controller(human, 0)
    cam = None
    if cam_pawn is not None:
        ai = cam_pawn
    if mode == 'ai' and ai is not None:
        cam = _use_pawn_camera(ai)
        pc.set_view_target_with_blend(ai, 0.0)
    unreal.GameplayStatics.set_global_time_dilation(human, dilation if delay <= 0.0 else 1.0)
    outdir = os.path.join(unreal.Paths.project_saved_dir(), 'Screenshots', 'WindowsEditor')
    os.makedirs(outdir, exist_ok=True)
    csvf = open(os.path.join(outdir, prefix + '_samples.csv'), 'w', newline='')
    wr = csv.writer(csvf)
    wr.writerow(['frame', 't', 'hx', 'hy', 'hz', 'hswim', 'hbreath', 'hsub', 'hsubs', 'heffort', 'hspeed', 'hcarry',
                 'ax', 'ay', 'az', 'aswim', 'abreath', 'astate', 'acarry', 'px', 'py', 'pz', 'pcarrier', 'pmotion',
                 'steal_ok', 'blade_dist', 'ai_blade_dist', 'goalW', 'goalB'])
    t0 = unreal.GameplayStatics.get_time_seconds(human)
    _S.update(dict(prefix=prefix, seconds=seconds, fps=fps, mode=mode, script=script, human=human, ai=ai,
                   puck=puck, aictrl=aictrl, sub=sub, acts=acts, pc=pc, cam=cam, csv=csvf, wr=wr, t0=t0,
                   next_t=0.0, frame=0, res=res, cam_offset=cam_offset, cam_target_fwd=cam_target_fwd,
                   done=False, last_shot=-1, delay=delay, dilation=dilation, setup=setup, armed=(delay <= 0.0)))
    _S['handle'] = unreal.register_slate_post_tick_callback(_tick)
    return 'started %s: human=%s ai=%s sub=%s acts=%s' % (prefix, human.get_name(), ai.get_name() if ai else None,
                                                          sub is not None, sorted(acts.keys()))


def _gm():
    w = _pie_world()
    return unreal.GameplayStatics.get_game_mode(_S['human'])


def _tick(dt):
    S = _S
    if S.get('done') or not S:
        return
    human = S['human']
    try:
        t = unreal.GameplayStatics.get_time_seconds(human) - S['t0']
    except Exception:
        stop(); return
    # ---- delayed start: run at full speed until `delay` sim seconds, then slow down and record ----
    if not S['armed']:
        if t < S['delay']:
            if S['setup'] is not None:
                try:
                    S['setup'](t)
                except Exception as e:
                    unreal.log_warning('setup error: %r' % e)
            return
        S['armed'] = True
        S['t0'] = unreal.GameplayStatics.get_time_seconds(human)
        unreal.GameplayStatics.set_global_time_dilation(human, S['dilation'])
        t = 0.0
    # ---- drive the human every real frame (input is per-frame) ----
    sc = S['script']
    if sc is not None:
        try:
            cmd = sc(t) or {}
        except Exception as e:
            unreal.log_warning('script error: %r' % e); cmd = {}
        mv = cmd.get('move', (0.0, 0.0))
        if mv != (0.0, 0.0):
            _inject(S['sub'], S['acts'], 'IA_Move', (mv[0], mv[1], 0.0))
        if cmd.get('descend'):
            _inject(S['sub'], S['acts'], 'IA_Descend', (1.0, 0.0, 0.0))
        if cmd.get('ascend'):
            _inject(S['sub'], S['acts'], 'IA_Ascend', (1.0, 0.0, 0.0))
        if cmd.get('sprint'):
            _inject(S['sub'], S['acts'], 'IA_Sprint', (1.0, 0.0, 0.0))
        if cmd.get('stick'):
            _inject(S['sub'], S['acts'], 'IA_Stick', (1.0, 0.0, 0.0))
        if cmd.get('look'):
            _inject(S['sub'], S['acts'], 'IA_Look', (cmd['look'][0], cmd['look'][1], 0.0))
    # ---- camera ----
    cam = S['cam']
    ai = S['ai']
    if cam is not None:
        _update_pawn_camera(cam)
    # ---- frame gate ----
    if t < S['next_t']:
        return
    S['next_t'] += 1.0 / S['fps']
    i = S['frame']
    S['frame'] = i + 1
    name = '%s_%04d' % (S['prefix'], i)
    unreal.AutomationLibrary.take_high_res_screenshot(S['res'][0], S['res'][1], name)
    # ---- sample ----
    try:
        hb = human.get_breath()
        puck = S['puck']
        gm = _gm()
        hl = human.get_actor_location()
        al = ai.get_actor_location() if ai else unreal.Vector(0, 0, 0)
        pl = puck.get_actor_location() if puck else unreal.Vector(0, 0, 0)
        carrier = puck.get_carrier() if puck else None
        ab = ai.get_breath() if ai else None
        row = [i, round(t, 3), round(hl.x), round(hl.y), round(hl.z), human.get_swim_state().value,
               round(hb.get_breath_fraction(), 3), int(hb.is_snorkel_submerged()), round(hb.get_submerged_seconds(), 2),
               round(hb.get_effort(), 2), round(human.get_velocity().length()), int(human.get_editor_property('carried_puck') is not None),
               round(al.x), round(al.y), round(al.z), ai.get_swim_state().value if ai else -1,
               round(ab.get_breath_fraction(), 3) if ab else -1, S['aictrl'].get_ai_state_name() if S['aictrl'] else '',
               int(ai.get_editor_property('carried_puck') is not None) if ai else -1,
               round(pl.x), round(pl.y), round(pl.z, 1), carrier.get_name() if carrier else '', puck.get_motion_state().value if puck else -1,
               int(human.can_steal_now()), round((human.get_stick_point() - pl).length(), 1),
               round((ai.get_stick_point() - pl).length(), 1) if ai else -1,
               gm.get_editor_property('score_white') if gm else -1, gm.get_editor_property('score_black') if gm else -1]
        S['wr'].writerow(row)
    except Exception as e:
        S['wr'].writerow([i, round(t, 3), 'ERR', repr(e)])
    if t >= S['seconds']:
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
    try:
        S['csv'].close()
    except Exception:
        pass
    try:
        human = S['human']
        unreal.GameplayStatics.set_global_time_dilation(human, 1.0)
        if S.get('cam') is not None:
            S['pc'].set_view_target_with_blend(human, 0.0)
            S['cam'].set_active(False)
    except Exception as e:
        unreal.log_warning('stop cleanup: %r' % e)
    n = S.get('frame', 0)
    _S.clear()
    return 'stopped after %d frames' % n


def status():
    if not _S:
        return 'idle'
    return 'frame %d t %.2f' % (_S['frame'], _S['next_t'])


# ---- helpers usable from exec_python -------------------------------------
def teleport_human(x, y, z, yaw=0.0):
    human, _ = _find_pawns()
    human.set_actor_location_and_rotation(unreal.Vector(x, y, z), unreal.Rotator(0, 0, yaw), False, True)
    pc = unreal.GameplayStatics.get_player_controller(human, 0)
    pc.set_control_rotation(unreal.Rotator(0, 0, yaw))
    return str(human.get_actor_location())


def snapshot():
    human, ai = _find_pawns()
    puck = _find_puck()
    c = _find_ai_ctrl()
    gm = unreal.GameplayStatics.get_game_mode(human)
    d = dict(h=tuple(round(v) for v in human.get_actor_location().to_tuple()), hswim=human.get_swim_state().value,
             hbreath=round(human.get_breath().get_breath_fraction(), 3), hsub=human.get_breath().is_snorkel_submerged(),
             hcarry=human.get_editor_property('carried_puck') is not None, hsteal=human.can_steal_now(),
             hblade=round((human.get_stick_point() - puck.get_actor_location()).length(), 1) if puck else None,
             a=tuple(round(v) for v in ai.get_actor_location().to_tuple()) if ai else None,
             aswim=ai.get_swim_state().value if ai else None, abreath=round(ai.get_breath().get_breath_fraction(), 3) if ai else None,
             astate=c.get_ai_state_name() if c else None, acarry=ai.get_editor_property('carried_puck') is not None if ai else None,
             p=tuple(round(v) for v in puck.get_actor_location().to_tuple()) if puck else None,
             pcarrier=puck.get_carrier().get_name() if puck and puck.get_carrier() else None,
             score=(gm.get_editor_property('score_white'), gm.get_editor_property('score_black')) if gm else None)
    return d
