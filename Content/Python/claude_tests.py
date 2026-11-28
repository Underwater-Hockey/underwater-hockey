"""Scripted PIE tests for Underwater Hockey (editor-side Python, driven over MCP)."""
import unreal, time
import claude_recorder as R

T = {}


def _log(msg):
    T.setdefault('log', []).append('%.2f %s' % (time.time() - T.get('t0', time.time()), msg))
    unreal.log('[TEST] ' + msg)


def steal_test(setup_dist=70.0):
    """Human steals the puck off the AI, then the AI steals it back.

    Phases: wait(AI carrying at bottom) -> freeze AI -> teleport human behind the puck -> settle ->
    nudge so the blade tip is inside 25 cm -> press LMB -> verify -> unfreeze AI -> wait for AI steal.
    """
    stop()
    human, ai = R._find_pawns()
    puck = R._find_puck()
    ctrl = R._find_ai_ctrl()
    sub, acts = R._find_input(human)
    T.update(dict(phase='wait_ai_carry', human=human, ai=ai, puck=puck, ctrl=ctrl, sub=sub, acts=acts,
                  t0=time.time(), phase_t=time.time(), press=0, result={}, setup_dist=setup_dist, log=[]))
    T['handle'] = unreal.register_slate_post_tick_callback(_steal_tick)
    return 'steal test started'


def _steal_tick(dt):
    if not T or T.get('done'):
        return
    human, ai, puck, ctrl = T['human'], T['ai'], T['puck'], T['ctrl']
    now = time.time()
    ph = T['phase']
    carrier = puck.get_carrier()
    pl = puck.get_actor_location()
    try:
        if ph == 'wait_ai_carry':
            if carrier == ai and ctrl.get_ai_state_name() == 'AttackGoal' and 1700 < pl.x < 2600:
                ai.set_editor_property('custom_time_dilation', 0.001)
                fwd = ai.get_actor_forward_vector(); fwd.z = 0; fwd = fwd.normal()
                T['fwd'] = fwd
                right = unreal.Vector(-fwd.y, fwd.x, 0.0)
                # Beside the puck (off the AI's right shoulder), on the bottom, facing inward so the pusher reaches onto it.
                loc = pl + right * T['setup_dist']
                loc.z = -260.0
                yaw = (right * -1.0).rotator().yaw
                human.set_actor_location_and_rotation(loc, unreal.Rotator(0, 0, yaw), False, True)
                pc = unreal.GameplayStatics.get_player_controller(human, 0)
                pc.set_control_rotation(unreal.Rotator(0, 0, yaw))
                human.get_snorkeler_movement().set_descend_held(True)
                T['phase'] = 'settle'; T['phase_t'] = now
                _log('AI frozen at %s carrying; human teleported to %s yaw %.0f' % (ai.get_actor_location(), loc, yaw))
        elif ph == 'settle':
            if now - T['phase_t'] > 1.5:
                blade = human.get_stick_point()
                d = pl - blade
                T['phase'] = 'nudge'; T['phase_t'] = now
                _log('settled: swim=%s blade->puck %.1f cm (dx %.1f dy %.1f)' % (human.get_swim_state(), d.length(), d.x, d.y))
        elif ph == 'nudge':
            blade = human.get_stick_point()
            d = pl - blade
            d.z = 0
            if d.length() > 22.0:
                # Move the body so the blade tip lands ~15 cm short of the puck.
                shift = d - d.normal() * 15.0
                loc = human.get_actor_location() + shift
                human.set_actor_location(loc, False, True)
                T['phase_t'] = now
            elif now - T['phase_t'] > 0.3:
                T['phase'] = 'press'; T['phase_t'] = now
                T['result']['pre_can_steal'] = human.can_steal_now()
                T['result']['pre_blade_dist'] = round((human.get_stick_point() - pl).length(), 1)
                T['result']['pre_blade_dist_raw'] = round((human.get_editor_property('stick_blade_tip').get_world_location() - pl).length(), 1)
                T['result']['pre_carrier'] = carrier.get_name() if carrier else None
                T['result']['human_swim'] = str(human.get_swim_state())
                T['result']['human_z'] = round(human.get_actor_location().z, 1)
                _log('in range: can_steal=%s blade %.1f cm' % (T['result']['pre_can_steal'], T['result']['pre_blade_dist']))
        elif ph == 'press':
            if T['press'] < 2:
                R._inject(T['sub'], T['acts'], 'IA_Stick', (1.0, 0.0, 0.0))
                T['press'] += 1
            elif now - T['phase_t'] > 0.5 and 'inject_result' not in T['result']:
                T['result']['inject_result'] = carrier.get_name() if carrier else None
                if carrier != human:
                    T['result']['direct_call'] = human.try_steal_puck()
                    _log('injection did not transfer; direct try_steal_puck() -> %s' % T['result']['direct_call'])
                T['phase_t'] = now
            elif now - T['phase_t'] > 0.3 and 'inject_result' in T['result']:
                T['result']['post_carrier'] = carrier.get_name() if carrier else None
                T['result']['human_carries'] = human.get_editor_property('carried_puck') is not None
                T['result']['ai_carries'] = ai.get_editor_property('carried_puck') is not None
                _log('after press: carrier=%s' % T['result']['post_carrier'])
                ai.set_editor_property('custom_time_dilation', 1.0)
                T['phase'] = 'wait_ai_steal'; T['phase_t'] = now
                T['ai_states'] = []
        elif ph == 'wait_ai_steal':
            st = ctrl.get_ai_state_name()
            if not T['ai_states'] or T['ai_states'][-1][1] != st:
                T['ai_states'].append((round(now - T['phase_t'], 2), st))
            if carrier == ai:
                T['result']['ai_stole_back_after_s'] = round(now - T['phase_t'], 2)
                T['result']['ai_steal_blade_dist'] = round((ai.get_stick_point() - pl).length(), 1)
                T['result']['ai_states'] = T['ai_states']
                _log('AI stole it back after %.2f s' % (now - T['phase_t']))
                stop()
            elif now - T['phase_t'] > 25:
                T['result']['ai_stole_back_after_s'] = None
                T['result']['ai_states'] = T['ai_states']
                _log('AI did not steal back within 25 s; carrier=%s' % (carrier.get_name() if carrier else None))
                stop()
    except Exception as e:
        _log('ERR %r' % e)
        stop()


def stop():
    if not T:
        return 'idle'
    T['done'] = True
    try:
        T['human'].get_snorkeler_movement().set_descend_held(False)
    except Exception:
        pass
    h = T.pop('handle', None)
    if h is not None:
        try:
            unreal.unregister_slate_post_tick_callback(h)
        except Exception:
            pass
    try:
        T['ai'].set_editor_property('custom_time_dilation', 1.0)
    except Exception:
        pass
    return 'stopped'


def status():
    if not T:
        return 'idle'
    return dict(phase=T.get('phase'), result=T.get('result'), log=T.get('log'), done=T.get('done', False))
