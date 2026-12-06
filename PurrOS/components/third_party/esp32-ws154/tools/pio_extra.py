import os

Import("env")


def defined(name):
    for define in env.get("CPPDEFINES", []):
        if (define[0] if isinstance(define, (list, tuple)) else define) == name:
            return True
    return False


if defined("CONFIG_GAME_AUDIO_I2S_LOCK_SWAP"):
    framework = env.PioPlatform().get_package_dir("framework-espidf")
    if framework:
        env.Append(CPPPATH=[os.path.join(framework, "components", "esp_driver_i2s")])


components = env.GetProjectOption("custom_ws154_components", "").split()
if components:
    env["SRC_FILTER"] = " ".join(["-<*>"] + ["+<%s/>" % name for name in components])
