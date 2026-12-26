"""Plays the PC build as a phone's GPU: its Vulkan limits, features, extensions and formats, over this PC's own driver,
with the validation layer in between (docs/android/gpus.md).

    python tools/android/phone_gpu/phone_gpu.py <profile> [--seconds 120] [--script input.txt] [--snaps 60,90]
                                                [--game "--a=1 --b=2"] [--exe out/pc] [--sdk C:/VulkanSDK/1.4.x] [--sync]

<profile> is a report's number at vulkan.gpuinfo.org (its JSON profile is downloaded once into out/phone_gpu) or a
profile's file. What this PC's GPU cannot do is left out of it: a feature both lack is not simulated, it is just
missing. The game's window stays minimized and muted; its log is <exe>/logs/phone_gpu.log, and what the validator said
goes to out/phone_gpu/<name>/validation.txt and to the console, by kind. --sync has it look for missing barriers too:
what one pass writes and another reads, or writes again, with nothing between them that makes it wait.

It needs the Vulkan SDK (or its folder of layers: VkLayer_khronos_profiles and VkLayer_khronos_validation), found by
VULKAN_SDK, --sdk or ../_tools/vulkan-sdk.
"""
import argparse
import collections
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
OUT = os.path.join(ROOT, "out", "phone_gpu")
PROFILE_LAYER, VALIDATION_LAYER = "VK_LAYER_KHRONOS_profiles", "VK_LAYER_KHRONOS_validation"


def slashes(path):
    return path.replace("\\", "/")


def load(profile):
    """The profile's JSON and a name for its folder."""
    if os.path.isfile(profile):
        return json.load(open(profile, encoding="utf-8")), os.path.splitext(os.path.basename(profile))[0]
    if not profile.isdigit():
        sys.exit("%s: neither a file nor a report's number" % profile)
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, "report_%s.json" % profile)
    if not os.path.exists(path):
        request = urllib.request.Request("https://vulkan.gpuinfo.org/api/v3/getprofile.php?id=" + profile,
                                         headers={"User-Agent": "Mozilla/5.0"})
        data = urllib.request.urlopen(request, timeout=60).read()
        json.loads(data.decode("utf-8"))  # a page of an error is not kept
        open(path, "wb").write(data)
    return json.load(open(path, encoding="utf-8")), "report_" + profile


def settings(folder, name, validation, sync=False):
    lines = [
        "khronos_profiles.profile_emulation = true",
        "khronos_profiles.profile_dirs = " + slashes(folder),
        "khronos_profiles.profile_name = " + name,
        "khronos_profiles.simulate_capabilities = SIMULATE_API_VERSION_BIT,SIMULATE_FEATURES_BIT,"
        "SIMULATE_PROPERTIES_BIT,SIMULATE_EXTENSIONS_BIT,SIMULATE_FORMATS_BIT",
        "khronos_profiles.debug_actions = DEBUG_ACTION_FILE_BIT",
        "khronos_profiles.debug_filename = " + slashes(os.path.join(folder, "profile.txt")),
        "khronos_profiles.debug_file_clear = true",
        "khronos_profiles.debug_reports = DEBUG_REPORT_WARNING_BIT,DEBUG_REPORT_ERROR_BIT",
    ]
    if validation:
        lines += [
            "khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG",
            "khronos_validation.log_filename = " + slashes(validation),
            "khronos_validation.report_flags = error",
            "khronos_validation.enable_message_limit = true",
            "khronos_validation.duplicate_message_limit = 4",
        ]
        if sync:  # the last two are off by themselves: what the shaders read, and a pass on what the one before wrote
            lines += ["khronos_validation.validate_sync = true",
                      "khronos_validation.syncval_shader_accesses_heuristic = true",
                      "khronos_validation.syncval_load_op_after_store_op_validation = true"]
    path = os.path.join(folder, "vk_layer_settings.txt")
    open(path, "w").write("\n".join(lines) + "\n")
    return path


def environment(layers, chain, path):
    # the validation layer goes first, nearer the game: it checks the calls against what the phone says it has
    # and, as every test: no lobby, no Discord status, no sound (tools/online/test_env.ps1)
    return dict(os.environ, VK_LAYER_PATH=layers, VK_INSTANCE_LAYERS=os.pathsep.join(chain), VK_LAYER_SETTINGS_PATH=path,
                REX_MK9_LOBBY_URL="off", REX_MK9_DISCORD_PRESENCE="false", REX_AUDIO_MUTE="true",
                REX_WINDOW_START_MINIMIZED="true")


def prepare(profile, name, layers):
    """The profile as this PC's GPU can play it, in its own folder. Its name inside the file."""
    folder = os.path.join(OUT, name)
    os.makedirs(folder, exist_ok=True)
    inside = next(iter(profile["profiles"]))
    device = profile["capabilities"]["device"]
    text = subprocess.run(["vulkaninfo"], capture_output=True, text=True, errors="replace").stdout
    here = set(re.findall(r"^\s*(VK_\w+)\s*: extension revision", text, re.M))
    for extension in [e for e in device.get("extensions", {}) if e not in here]:
        del device["extensions"][extension]
    # The depth of 24 bits a phone has and this PC's GPU does not: taken as there, the driver dies.
    # (vulkaninfo names the formats its images can have.) The one of 32 in its place.
    formats = device.get("formats", {})
    if "VK_FORMAT_D24_UNORM_S8_UINT" in formats and "FORMAT_D24_UNORM_S8_UINT" not in text:
        formats.setdefault("VK_FORMAT_D32_SFLOAT_S8_UINT", formats["VK_FORMAT_D24_UNORM_S8_UINT"])
        del formats["VK_FORMAT_D24_UNORM_S8_UINT"]
    path = settings(folder, inside, None)
    for turn in range(4):
        json.dump(profile, open(os.path.join(folder, name + ".json"), "w", encoding="utf-8"))
        subprocess.run(["vulkaninfo"], capture_output=True, env=environment(layers, [PROFILE_LAYER], path))
        warnings = open(os.path.join(folder, "profile.txt"), encoding="utf-8", errors="replace").read()
        lacks = set(re.findall(r"'(\w+)' profile value is enabled in the profile, but the device", warnings))
        changed = False
        for group in ("features", "properties"):
            for struct_name, struct in device.get(group, {}).items():
                # the warnings name the feature, not whose: first the EXT twin's of one that is Khronos' or core too
                # (bufferDeviceAddress of VK_EXT_buffer_device_address), then, if that was not it, everybody's
                if turn == 0 and not struct_name.endswith("EXT") and any(
                        name.endswith("EXT") and lacks & other.keys() & struct.keys()
                        for name, other in device.get(group, {}).items()):
                    continue
                for values in [struct] + [v for v in struct.values() if isinstance(v, dict)]:
                    for key in lacks & values.keys():
                        if values[key] is True:
                            values[key] = False
                            changed = True
        if not changed and turn:
            break
    return folder, inside


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("profile")
    parser.add_argument("--seconds", type=int, default=120)
    parser.add_argument("--script", default="", help="mk9_input_script_file")
    parser.add_argument("--snaps", default="", help="seconds at which to save the picture (<exe>/captures)")
    parser.add_argument("--game", default="", help="more arguments for the game")
    parser.add_argument("--sync", action="store_true", help="synchronization too")
    parser.add_argument("--exe", default=os.path.join(ROOT, "out", "pc"))
    parser.add_argument("--sdk", default=os.environ.get("VULKAN_SDK") or os.path.join(ROOT, "..", "_tools", "vulkan-sdk"))
    options = parser.parse_args()

    layers = os.path.join(options.sdk, "Bin")
    if not os.path.exists(os.path.join(layers, "VkLayer_khronos_profiles.json")):
        sys.exit("no VkLayer_khronos_profiles in %s (--sdk)" % layers)
    profile, name = load(options.profile)
    folder, inside = prepare(profile, name, os.path.normpath(layers))
    validation = os.path.join(folder, "validation.txt")
    if os.path.exists(validation):
        os.remove(validation)
    env = environment(os.path.normpath(layers), [VALIDATION_LAYER, PROFILE_LAYER], settings(folder, inside, validation, options.sync))
    env["REX_MK9_SNAPSHOT_S"] = options.snaps

    exe = os.path.abspath(options.exe)
    # a start that fails on Vulkan leaves another API in the player's options: they go back as they were
    kept = [p for p in (os.path.join(exe, "mk9.toml"), os.path.join(exe, "logs", "renderer_start.txt")) if os.path.exists(p)]
    for path in kept:
        shutil.copy2(path, path + ".phone_gpu")
    arguments = [os.path.join(exe, "mk9.exe" if os.name == "nt" else "mk9"), "--renut_gpu_backend=vulkan", "--renut_vulkan_11=true",
                 "--audio_mute=true", "--window_start_minimized=true", "--log_file=logs/phone_gpu.log",
                 "--mk9_discord_presence=false"]
    if options.script:
        arguments.append("--mk9_input_script_file=" + os.path.abspath(options.script))
    game = subprocess.Popen(arguments + options.game.split(), cwd=exe, env=env)
    try:
        game.wait(options.seconds)
        print("the game ended by itself: %d" % game.returncode)
    except subprocess.TimeoutExpired:
        game.kill()
        game.wait()
    finally:
        time.sleep(0.5)
        for path in kept:
            os.replace(path + ".phone_gpu", path)

    log = open(os.path.join(exe, "logs", "phone_gpu.log"), encoding="utf-8", errors="replace").read()
    for line in log.splitlines():
        if "Renderer: " in line or "Vulkan draws: " in line or "[renut_gpu]" in line and "[error]" in line:
            print(line[line.find("]") + 2:][:240])
    said = open(validation, encoding="utf-8", errors="replace").read() if os.path.exists(validation) else ""
    kinds = collections.Counter(re.findall(r"Validation Error: \[ (\S+) \]", said))
    print("validation: %s" % ("nothing" if not kinds else ""))
    for kind, count in kinds.most_common():
        print("  %d x %s" % (count, kind))
    return 1 if kinds else 0


if __name__ == "__main__":
    sys.exit(main())
