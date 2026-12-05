# BLE usermod build script (run by PlatformIO via library.json "extraScript").
#
# Pairing type: LE Secure Connections only, by compiling NimBLE's legacy pairing code out
# (MYNEWT_VAL_BLE_SM_LEGACY=0). NimBLE compiles its own sources without this usermod's headers,
# so the define has to be applied to the NimBLE library's build environment (similar to
# audioreactive_v1/override_sqrt.py, which patches arduinoFFT).
#
# To also accept legacy pairing (still paired + encrypted), add -D BLE_ALLOW_LEGACY_PAIRING
# to the env's build_flags. usermod_ble.cpp stops the build if this script didn't apply.
Import("env")
from SCons.Script import DefaultEnvironment

NIMBLE_LIB = "NimBLE-Arduino"
SC_ONLY = [("MYNEWT_VAL_BLE_SM_LEGACY", 0)]


def is_defined(name):
    for d in env.get("CPPDEFINES", []):
        if (d[0] if isinstance(d, (tuple, list)) else d) == name:
            return True
    return False


if is_defined("BLE_ALLOW_LEGACY_PAIRING"):
    print("BLE usermod: legacy pairing allowed (BLE_ALLOW_LEGACY_PAIRING)")
else:
    # PlatformIO sets up libraries one at a time, each cloning the global environment, and runs this
    # script while setting up this usermod. NimBLE (this usermod's dependency) is normally set up later,
    # so it inherits the define from the global environment; if it was set up earlier, patch it directly.
    DefaultEnvironment().Append(CPPDEFINES=SC_ONLY)
    for lb in env.GetLibBuilders():
        if lb.name == NIMBLE_LIB:
            lb.env.Append(CPPDEFINES=SC_ONLY)
    env.Append(CPPDEFINES=SC_ONLY)  # this usermod, so its compile-time check sees the same value
    print("BLE usermod: Secure Connections pairing only (MYNEWT_VAL_BLE_SM_LEGACY=0)")
