# BLE usermod build script (run by PlatformIO via library.json "extraScript").
#
# Pairing type: LE Secure Connections only, by compiling NimBLE's legacy pairing code out
# (MYNEWT_VAL_BLE_SM_LEGACY=0). NimBLE compiles its own sources without this usermod's headers,
# so the define has to be applied to the NimBLE library's build environment (similar to
# audioreactive_v1/override_sqrt.py, which patches arduinoFFT).
#
# To also accept legacy pairing (still paired + encrypted), add -D BLE_ALLOW_LEGACY_PAIRING
# to the env's build_flags. usermod_ble.cpp stops the build if this script didn't apply.
#
# Paired phones (bonds): 2, or -D BLE_MAX_BONDS=n (1 to 8). NimBLE also stores each paired phone's subscriptions
# (CCCD records), one per characteristic that can notify or indicate: SI and Request (usermod_ble.cpp) and
# GATT's Service Changed (ble_svc_gatt.c) = 3 per phone. When either store is full, NimBLE deletes the
# oldest pairing (ble_store_util_status_rr), so the subscription store is sized to match.
# usermod_ble.cpp checks this count at compile time.
Import("env")
from SCons.Script import DefaultEnvironment

NIMBLE_LIB = "NimBLE-Arduino"
SC_ONLY = [("MYNEWT_VAL_BLE_SM_LEGACY", 0)]
DEFAULT_MAX_BONDS = 2
MAX_MAX_BONDS = 8  # own limit, not NimBLE's: each phone takes RAM and flash, and the Bluetooth chip resolves private addresses for each one
CCCDS_PER_BOND = 3


def define_value(name):
    """Value of a -D define in the env's build flags: None if missing, True if it has no value."""
    for d in env.get("CPPDEFINES", []):
        if isinstance(d, (tuple, list)):
            if d[0] == name:
                return d[1]
        elif d == name:
            return True
    return None


def is_defined(name):
    return define_value(name) is not None


def apply_to_nimble(defines):
    # PlatformIO sets up libraries one at a time, each cloning the global environment, and runs this
    # script while setting up this usermod. NimBLE (this usermod's dependency) is normally set up later,
    # so it inherits the defines from the global environment; if it was set up earlier, patch it directly.
    DefaultEnvironment().Append(CPPDEFINES=defines)
    for lb in env.GetLibBuilders():
        if lb.name == NIMBLE_LIB:
            lb.env.Append(CPPDEFINES=defines)
    env.Append(CPPDEFINES=defines)  # this usermod, so its compile-time checks see the same values


nimble_defines = []
if is_defined("BLE_ALLOW_LEGACY_PAIRING"):
    print("BLE usermod: legacy pairing allowed (BLE_ALLOW_LEGACY_PAIRING)")
else:
    nimble_defines += SC_ONLY
    print("BLE usermod: Secure Connections pairing only (MYNEWT_VAL_BLE_SM_LEGACY=0)")

max_bonds = define_value("BLE_MAX_BONDS")
max_bonds = DEFAULT_MAX_BONDS if max_bonds is None else int(max_bonds)
if not 1 <= max_bonds <= MAX_MAX_BONDS:
    raise ValueError("BLE usermod: BLE_MAX_BONDS must be 1 to %d" % MAX_MAX_BONDS)
nimble_defines += [("MYNEWT_VAL_BLE_STORE_MAX_BONDS", max_bonds),
                   ("MYNEWT_VAL_BLE_STORE_MAX_CCCDS", max_bonds * CCCDS_PER_BOND)]
print("BLE usermod: %d paired phones, %d subscription records" % (max_bonds, max_bonds * CCCDS_PER_BOND))

apply_to_nimble(nimble_defines)
