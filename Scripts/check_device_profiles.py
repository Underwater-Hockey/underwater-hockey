"""Verify real UE 5.8 UDeviceProfileManager parent chains for PoolSnorkeler phone profiles.

Run headlessly via:
    UnrealEditor-Cmd.exe PoolSnorkeler.uproject -ExecutePythonScript=Scripts/check_device_profiles.py -RenderOffScreen -unattended -nosplash
"""
import sys
import unreal

ok = unreal.SnorkelerGraphicsSettings.verify_device_profile_chains()
if not ok:
    unreal.log_error('[check_device_profiles] Device profile chain verification FAILED.')
    sys.exit(1)
unreal.log('[check_device_profiles] Device profile chain verification PASSED.')
