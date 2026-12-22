"""Talks to DevKit's automation (src/devkit/automation.hpp; PhantomFX's lines: src/dev/devkit_link.cpp) in a dev build.

  fx.py [--copy] run <line> [<line> ...]   runs the lines as one command file and prints the result
  fx.py [--copy] status                    what the game is doing
  fx.py [--copy] probe <x> <y> [...]       the shadow and lamp probes at each render pixel
  fx.py [--copy] case [<name>]             records a debug case, as F9 does, and reports it (case.py)
  fx.py replay [<case>]                    a fresh automation copy with this build, back at a case's spot: the same
                                           map, place, time, weather, camera and settings, the case recorded again
                                           and compared; the latest case of either game by default
  fx.py scenario <name> "<why>" [<case>]   keeps a case as a scenario: its spot in scenarios.json with why it
                                           matters and its numbers as what to expect; the latest case by default
  fx.py scenarios [--accept] [<name> ...]  a fresh copy with this build through every scenario, or those named: says
                                           what got worse, with a before and after picture of each. --accept takes
                                           the run as what to expect from now on, after a change meant to show
  fx.py [--copy] pad [<button>]            a gamepad button to the copy, with no focus taken (a, b, start, ...)
  fx.py [--copy] show, hide                the copy's window on screen, or off it again, as it starts
  fx.py [--copy] boot                      steps the automation copy from launch into free roam
  fx.py [--copy] acc                       from free roam into the helicopter's cabin at Mother Base, once it plays
  fx.py [--copy] travel <map>              another free roam, once it plays
  fx.py [--copy] weather [<type> [<fog>]|off]  the game's sky: reads it, forces a type (0 sunny, 1 cloudy, 2 rainy,
                                           3 sandstorm, 4 foggy) or lets the missions choose again
  fx.py [--copy] clock [<seconds> [run]]   the time of day: reads it, or sets it there (since midnight) and stops it
                                           unless run
  fx.py png <file.dds> [<out.png>]         a texture as a picture
  fx.py diff <a.dds> <b.dds>               how much two captures differ, and a PNG of where

--copy talks to the automation copy of the game (install.ps1, launch.ps1); the default is the player's game.
"""
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image

# The two games; the environment names another install of either.
PLAYER_GAME = Path(os.environ.get("PHANTOM_FX_GAME", r"C:\Program Files (x86)\Steam\steamapps\common\MGS_TPP"))
AUTOMATION_GAME = Path(os.environ.get("PHANTOM_FX_AUTOMATION_GAME", Path.home() / "Documents" / "Development" / "mgsv-automation" / "game"))
LINK = "DevKit"
# What is expected of each scenario, in the repository; their pictures and depth, which stay on this machine.
SCENARIOS = Path(__file__).resolve().parent / "scenarios.json"
BASELINES = AUTOMATION_GAME.parent / "baselines"
# What of a case's state.txt says where it was.
PLACE = ("mission", "location", "cutscene", "player", "camera", "clock", "weather")

# DXGI formats the textures come in, as NumPy reads them.
R16G16B16A16_FLOAT, R10G10B10A2_UNORM, R8G8B8A8_UNORM, R8G8B8A8_UNORM_SRGB = 10, 24, 28, 29
R16G16_FLOAT, R32_FLOAT, R16_FLOAT, R8_UNORM = 34, 41, 54, 61
B8G8R8A8_UNORM, B8G8R8A8_UNORM_SRGB = 87, 91
HALF_TEXTURES = {R16G16B16A16_FLOAT: 4, R16G16_FLOAT: 2, R16_FLOAT: 1}

game_folder = PLAYER_GAME


def take_copy_flag(arguments):
    """`arguments` without a leading --copy, which turns these tools to the automation copy."""
    global game_folder
    if arguments[:1] != ["--copy"]:
        return arguments

    game_folder = AUTOMATION_GAME
    return arguments[1:]


def link():
    return game_folder / LINK


def cases():
    return link() / "cases"


# Seconds a command file may wait before the game takes it: it takes one each frame start, so far more is a stuck game.
PICKUP_TIMEOUT = 30.0
# Where each run's watch on PhantomFX.log stands: the log's size at the last look.
log_start = {}


def device_lost_since(_started):
    """Whether the game's log has reported a removed GPU device (DXGI_ERROR_DEVICE_REMOVED) since the last look. The
    offset moves on, so one removal is reported once and the log is never read from the start again."""
    log = game_folder / "PhantomFX.log"
    try:
        size = log.stat().st_size
    except FileNotFoundError:
        return False
    start = log_start.get(log, size)
    if size < start:
        start = 0  # A new game started and the log began again
    found = False
    with open(log, "rb") as file:
        file.seek(start)
        found = b"0x887A0005" in file.read()
    log_start[log] = size
    return found


class GameGone(RuntimeError):
    """The game exited or crashed: nothing will answer, so callers that wait out a slow start must not retry."""


def game_running():
    """Whether a game runs from game_folder."""
    try:
        return any(path.parent == game_folder for path in running_games())
    except (OSError, subprocess.TimeoutExpired):
        return True  # Not being able to ask is not an answer that the game is gone.


def run(lines, timeout=600.0):
    name = time.strftime("%Y%m%d-%H%M%S") + f"-{time.perf_counter_ns() % 1000000:06d}"
    partial = link() / f"{name}.partial"
    partial.write_text("\n".join(lines) + "\n")
    partial.rename(link() / f"{name}.cmd")
    result = link() / f"{name}.result"
    started_at = time.monotonic()
    deadline = started_at + timeout
    # A game that exits or crashes mid-command never answers: look every few seconds, not only at the deadline.
    next_check = time.monotonic() + 3
    while True:
        now = time.monotonic()
        if now > deadline:
            (link() / f"{name}.cmd").unlink(missing_ok=True)  # Not for a game that starts later
            raise TimeoutError(f"no result for {name} in {timeout} s: is a dev build running in {game_folder}?")
        if now > next_check:
            next_check = now + 3
            command = link() / f"{name}.cmd"
            if not game_running():
                command.unlink(missing_ok=True)
                raise GameGone(f"no game runs in {game_folder}: it exited or crashed before answering {name}")
            if device_lost_since(started_at):
                command.unlink(missing_ok=True)
                raise GameGone(f"the GPU device was removed (0x887A0005 in {game_folder / 'PhantomFX.log'}): nothing renders, nothing will answer")
            # The game takes a command file by deleting it, at its next frame start: one still there is a game not running frames.
            if command.exists() and now - started_at > PICKUP_TIMEOUT:
                command.unlink(missing_ok=True)
                raise GameGone(f"the game in {game_folder} took no command for {PICKUP_TIMEOUT:.0f} s: it is frozen or stuck loading")
        try:
            text = result.read_text()
            result.unlink()
            return text
        except (FileNotFoundError, PermissionError):  # Not there yet, or still being renamed into place
            time.sleep(0.05)


def texture(path):
    """A DDS file as written by saveTexture: its pixels as NumPy has them, and its DXGI format."""
    data = Path(path).read_bytes()
    height, width = struct.unpack_from("<II", data, 12)
    fmt = struct.unpack_from("<I", data, 128)[0]
    pixels = data[148:]
    if fmt in HALF_TEXTURES:
        channels = HALF_TEXTURES[fmt]
        values = np.frombuffer(pixels, np.float16).astype(np.float32)
        return (values if channels == 1 else values.reshape(-1, channels)).reshape(height, width, *([channels] if channels > 1 else [])), fmt
    if fmt == R32_FLOAT:
        return np.frombuffer(pixels, np.float32).reshape(height, width), fmt
    if fmt == R8_UNORM:
        return np.frombuffer(pixels, np.uint8).reshape(height, width), fmt
    if fmt in (R8G8B8A8_UNORM, R8G8B8A8_UNORM_SRGB):
        return np.frombuffer(pixels, np.uint8).reshape(height, width, 4), fmt
    if fmt in (B8G8R8A8_UNORM, B8G8R8A8_UNORM_SRGB):
        return np.frombuffer(pixels, np.uint8).reshape(height, width, 4)[..., [2, 1, 0, 3]], fmt
    if fmt == R10G10B10A2_UNORM:
        words = np.frombuffer(pixels, np.uint32).reshape(height, width)
        return np.stack([(words >> shift) & 1023 for shift in (0, 10, 20)], -1) / 1023.0, fmt

    raise ValueError(f"DXGI format {fmt} is not handled")


def linear_light(path):
    """A saved back buffer as linear light, whatever its format: PQ nits over 203 for HDR10, else sRGB."""
    pixels, fmt = texture(path)
    if fmt == R10G10B10A2_UNORM:
        m1, m2, c1, c2, c3 = 0.1593017578125, 78.84375, 0.8359375, 18.8515625, 18.6875
        power = pixels ** (1 / m2)
        return 10000 / 203 * (np.maximum(power - c1, 0) / (c2 - c3 * power)) ** (1 / m1)
    if fmt == R16G16B16A16_FLOAT:
        return np.maximum(pixels[..., :3], 0)

    encoded = pixels[..., :3] / 255.0
    return np.where(encoded <= 0.04045, encoded / 12.92, ((encoded + 0.055) / 1.055) ** 2.4)


def shown(light):
    """Linear light as a picture, its highlights rolled off so HDR frames stay readable."""
    rolled = light / (1 + light / 4)
    return (np.clip(rolled, 0, 1) ** (1 / 2.2) * 255).astype(np.uint8)


def png(path, out=None):
    out = out or str(Path(path).with_suffix(".png"))
    pixels, fmt = texture(path)
    if pixels.ndim == 2:
        picture = (np.clip(pixels, 0, 1) * 255).astype(np.uint8) if pixels.dtype != np.uint8 else pixels
    elif pixels.shape[-1] == 2:
        picture = (np.clip(np.abs(pixels) / 32, 0, 1) * 255).astype(np.uint8)[..., 0]
    else:
        picture = shown(linear_light(path))
    Image.fromarray(picture).save(out)

    return out


def diff(a, b):
    first, second = linear_light(a), linear_light(b)
    difference = np.abs(first - second).max(-1)
    print(f"pixels changed: {(difference > 0).mean() * 100:.3f}%  max: {difference.max():.3f}  mean: {difference.mean():.4f}")
    out = Path(b).with_name(Path(a).stem + "-vs-" + Path(b).stem + ".png")
    Image.fromarray((np.clip(difference * 4, 0, 1) * 255).astype(np.uint8)).save(out)
    print(f"map: {out}")


# One step towards the game from launch, whatever screen it is on: the start-up sequences and the title
# are Lua sequences (init_sequence.lua, title_sequence.lua), so each is moved on the way the game's own
# buttons would. Popups are closed, and the loading tips left as their key would. Sequences that wait for a
# click are skipped before they start, to where their click leads; the Konami login too, as it opens a
# notice that waits for one.
BOOT_STEP = """
if not gvars or not mvars or not vars then return "0 waiting" end
local skips = {
  Seq_Demo_ConfirmAutoSave = "Seq_Demo_StartSignIn",
  Seq_Demo_LogInKonamiServer = "Seq_Demo_CheckPatchDlcForInvitation",
  Seq_Demo_ShowDlcAnnouncePopup = "Seq_Demo_CheckPatchDlc",
}
local t = mvars.seq_sequenceTable
for name, nextName in pairs(skips) do
  local skipped = t and t[name]
  if skipped and not skipped.skippedByAutomation then
    skipped.OnEnter = function() TppSequence.SetNextSequence(nextName) end
    skipped.skippedByAutomation = true
  end
end
gvars.waitLoadingTipsEnd = false
local sequence = TppSequence.GetCurrentSequenceName()
if TppUiCommand.IsShowPopup() then
  TppUiCommand.ErasePopup()
elseif mvars.seq_nowWaitingPushEndLoadingTips then
  mvars.seq_nowWaitingPushEndLoadingTips = nil
  TppUI.FinishLoadingTips()
  GkEventTimerManager.Start("Timer_WaitStartingGame", 1)
elseif skips[sequence] then
  TppUiCommand.ErasePopup()
  TppSequence.SetNextSequence(skips[sequence])
elseif sequence == "Seq_Demo_StartHasTitleMission" then
  TppSequence.SetNextSequence("Seq_Game_PushStart")
elseif sequence == "Seq_Game_TitleMenu" then
  t.Seq_Game_TitleMenu.OnSelectContinue()
end
local playing = TppMission.IsFreeMission(vars.missionCode) and sequence ~= nil and sequence ~= "" and sequence ~= "Seq_Mission_Prepare"
return vars.missionCode .. " " .. tostring(sequence) .. (playing and " playing" or "")
""".strip().replace("\n", " ")


def game_window():
    """The selected game's window, by its process's path: the title alone would match another copy."""
    try:
        import ctypes
        from ctypes import wintypes

        user32, kernel32 = ctypes.windll.user32, ctypes.windll.kernel32
    except (AttributeError, OSError):
        return 0

    wanted = str(game_folder.resolve()).lower()
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def look(window, _):
        if not user32.IsWindowVisible(window):
            return True
        process = wintypes.DWORD()
        user32.GetWindowThreadProcessId(window, ctypes.byref(process))
        handle = kernel32.OpenProcess(0x1000, False, process)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not handle:
            return True
        try:
            path = ctypes.create_unicode_buffer(1024)
            size = wintypes.DWORD(len(path))
            if kernel32.QueryFullProcessImageNameW(handle, 0, path, ctypes.byref(size)) and str(Path(path.value).parent).lower() == wanted:
                found.append(window)
        finally:
            kernel32.CloseHandle(handle)
        return True

    user32.EnumWindows(look, 0)

    return found[0] if found else 0





def state_field(name):
    """One `state` line, as the game reports it."""
    for line in run(["state"]).splitlines():
        if line.startswith(name + "="):
            return line

    return ""


def weather(setting=None, fog=None):
    """The sky's weather: reads it, forces a type (0 sunny, 1 cloudy, 2 rainy, 3 sandstorm, 4 foggy), or `off`."""
    if setting is None:
        return state_field("weather")
    line = "weather off" if setting == "off" else f"weather {setting}" + (f" {fog}" if fog is not None else "")
    run([line])

    return state_field("weather")


def time_of_day(seconds=None, run_clock=False):
    """The clock: reads it, or sets it (seconds since midnight), stopped there unless `run_clock`."""
    if seconds is None:
        return state_field("clock")
    run([f"clock {seconds:g}" + (" run" if run_clock else "")])

    return state_field("clock")


def view(show=True):
    """Shows the copy's window on screen, or hides it off-screen again as launch.ps1 leaves it. Returns whether the
    game's window was there. Only the automation copy's window moves, never the player's."""
    if game_folder.resolve() != AUTOMATION_GAME.resolve():
        raise SystemExit("show and hide move the automation copy's window, never the player's: use --copy.")

    import ctypes
    from ctypes import wintypes

    user32 = ctypes.windll.user32
    hwnd = game_window()
    if not hwnd:
        return False

    class Rect(ctypes.Structure):
        _fields_ = [("left", wintypes.LONG), ("top", wintypes.LONG), ("right", wintypes.LONG), ("bottom", wintypes.LONG)]

    marker = link() / "visible"
    if show:
        marker.touch(exist_ok=True)
    else:
        marker.unlink(missing_ok=True)

    rect = Rect()
    user32.GetWindowRect(hwnd, ctypes.byref(rect))
    width, height = rect.right - rect.left, rect.bottom - rect.top
    if show:
        work = Rect()
        user32.SystemParametersInfoW(0x0030, 0, ctypes.byref(work), 0)  # SPI_GETWORKAREA
        area_width, area_height = work.right - work.left, work.bottom - work.top
        width, height = min(width, area_width), min(height, area_height)
        user32.SetWindowPos(hwnd, 0, work.left + (area_width - width) // 2, work.top + (area_height - height) // 2, width, height, 0x0040)  # SWP_SHOWWINDOW
        user32.SetForegroundWindow(hwnd)
    else:
        user32.SetWindowPos(hwnd, 0, -6000, 100, 0, 0, 0x0011)  # SWP_NOSIZE | SWP_NOACTIVATE: off-screen, as launched

    return True


def press_pad(button="a"):
    """A gamepad button to the game, through the file DevKit's XInput hook watches: the game reads it every frame, so
    no window is brought forward and the user's focus is not touched. Works while the game loop is stopped."""
    trigger = link() / "pad"
    partial = trigger.with_name("pad.tmp")
    partial.write_text(button + "\n", encoding="utf-8")
    partial.replace(trigger)

    return True


def press_enter():
    """A confirm for the notices before the game's scripts run (autosave, online information): a gamepad A, which the
    game reads without any window taking the keyboard."""
    return press_pad("a")


def press_space():
    """The button a screen that waits for one takes: a gamepad A, which reaches the game even while its loop is
    stopped, with no focus taken from the user."""
    return press_pad("a")


def wait_for_scripts(timeout=120.0, least_seconds=45.0):
    """Until the game is far enough through start-up to answer a Lua call. With another mod's hooks over the
    game's Lua (Infinite Heaven's IHHook), a call too early can crash the game, so the first 45 s only presses
    the notices away and watches the process; from then on a camera and a frame past 200 mean it is ready."""
    started = time.monotonic()
    deadline = started + timeout
    last_press = 0.0
    # A game already in play answers at once; nothing is pressed into it.
    try:
        line = run(["status"], timeout=5).splitlines()[1]
    except (TimeoutError, FileNotFoundError, IndexError, GameGone):  # Gone may be not up yet: the loop below allows for it
        line = ""
    frame = re.match(r"frame (\d+)", line)
    if frame and int(frame.group(1)) > 200 and " camera " in f" {line} " and "no camera yet" not in line:
        return

    print("waiting for the game's scripts; pressing its startup notices away", flush=True)
    while time.monotonic() < deadline:
        now = time.monotonic()
        # The process can take a few seconds to appear after launch.ps1 starts it.
        if now - started > 15 and not game_running():
            raise GameGone(f"no game runs in {game_folder}: read {link() / 'launch.log'}")
        if now - last_press > 2.5:
            press_enter()
            press_space()  # The startup notices take Enter; a loading screen before loop start takes Space
            last_press = now

        if now - started < least_seconds:
            time.sleep(0.4)
            continue

        try:
            line = run(["status"], timeout=5).splitlines()[1]
        except (TimeoutError, FileNotFoundError, IndexError):
            time.sleep(0.3)
            continue

        frame = re.match(r"frame (\d+)", line)
        if frame and int(frame.group(1)) > 200 and " camera " in f" {line} " and "no camera yet" not in line:
            print(f"the game's scripts answer after {time.monotonic() - started:.0f} s", flush=True)
            return

        time.sleep(0.3)

    raise TimeoutError(f"the game's scripts did not answer after {timeout:.0f} s: read {link() / 'launch.log'}")


def boot(timeout=180.0):
    """Steps the game from wherever it is into free roam; returns the seconds it took. A loading screen that waits
    for a key gets a gamepad A every few seconds."""
    start = time.monotonic()
    wait_for_scripts()
    last = None
    pressed = 0.0
    while time.monotonic() - start < timeout:
        try:
            state = run([f"lua {BOOT_STEP}", "status"], timeout=30).splitlines()
        except (TimeoutError, FileNotFoundError):
            # The game is starting, or stalled where it is not reading commands: the key must still come.
            if time.monotonic() - pressed > 6:
                pressed = time.monotonic()
                press_space()
            continue

        if state[1] != last:
            print(f"{time.monotonic() - start:6.1f} s  {state[1]} | {state[3]}", flush=True)
            last = state[1]
        if state[1].endswith(" playing"):
            return time.monotonic() - start

        if time.monotonic() - pressed > 6:
            pressed = time.monotonic()
            press_space()

        time.sleep(0.5)

    raise TimeoutError(f"not in the game after {timeout} s")


def unstick(timeout=90.0):
    """Presses a copy past a loading screen or a sequence that waits for a key, without restarting it; returns the
    seconds it took to play."""
    start = time.monotonic()
    last = None
    while time.monotonic() - start < timeout:
        try:
            state = run([f"lua {BOOT_STEP}", "status"], timeout=20).splitlines()
        except (TimeoutError, OSError, PermissionError):
            press_space()
            time.sleep(1)
            continue

        if state[1] != last:
            print(f"{time.monotonic() - start:6.1f} s  {state[1]}", flush=True)
            last = state[1]
        if state[1].endswith(" playing"):
            return time.monotonic() - start

        press_space()
        time.sleep(1)

    raise TimeoutError(f"still not playing after {timeout} s; the game may need recover")


MAPS = {"afghanistan": 30010, "africa": 30020, "motherbase": 30050}


def travel(destination, place=None, timeout=180.0, again=False):
    """Leaves for another free roam, at `place` when given, and returns once it plays: after its loading has
    been seen to start. The game refuses to leave while busy (a fade, a save), so the request repeats until
    it goes. Each poll is a boot step, which closes popups and leaves the loading tips."""
    code = MAPS[destination]
    loading_seen = False
    sent = False
    asked = 0.0
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            state = run([f"lua {BOOT_STEP}"], timeout=max(1.0, min(20.0, deadline - time.monotonic()))).splitlines()[1].split()
        except TimeoutError:
            # Loading has stopped the loop: the key goes from here or never.
            if sent:
                loading_seen = True
            press_space()
            continue
        playing = state[-1] == "playing"
        if not playing:
            if sent:
                loading_seen = True
        elif loading_seen and state[0] == str(code):
            return
        if loading_seen and time.monotonic() - asked > 6:
            asked = time.monotonic()
            press_space()
        elif playing and not loading_seen and (again or state[0] != str(code)) and time.monotonic() - asked > 5:
            # Only from a free roam that plays: the game refuses a request during start-up (and says so in a toast, not
            # in the line's reply), and a refused one that counted as sent would make the start-up look like the loading.
            try:
                run([f"travel {destination}" + (f" {place}" if place else "")], timeout=max(1.0, min(30.0, deadline - time.monotonic())))
            except TimeoutError:
                press_space()
            sent = True
            asked = time.monotonic()
        time.sleep(0.5)

    raise TimeoutError(f"not in {destination} after {timeout} s")


# The helicopter's cabin between missions, by map (TppDefine.SYS_MISSION_ID's *_HELI).
CABINS = {40010, 40020, 40050}
# Where a free roam is arrived at on foot, by its mission code: the DevKit's travel's spots (src/devkit/travel.cpp, Destinations).
ARRIVALS = {30010: (1448.61, 337.787, 1466.4), 30020: (-510.73, 5.09, 1183.02), 30050: (9.1156, 8.7501, -42.4302)}


def cabin(code=40050, timeout=120.0):
    """Leaves for the cabin, or from it for a free roam, and returns once that plays. The title screen is the
    same scene, but the title moves on by itself: a freeze there can land in a loading screen, where nothing renders."""
    # The game's own TppMission.lua raises from a mission clear asked for before the mission scripts are up ("attempt to
    # index global 'svars'"), and under another mod's hooks an error becomes the game's death (0xC00000FF, 2026-11-08). So
    # the clear waits for the mission's globals and is called inside a pcall, whose error comes back as text.
    ready = 'lua tostring(type((svars))) .. " " .. tostring(type((gvars))) .. " " .. tostring(type((TppMission)))'
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        if run([ready]).splitlines()[-1] == "table table table":
            break
        run(["wait 30"])

    # Out to a free roam, on foot at its arrival spot, as the DevKit's travel arrives (src/devkit/travel.cpp): by helicopter
    # the game flew the player in, a cutscene, and at Mother Base the copy's save holds one of the base's cutscenes for the next
    # arrival (gvars.mbFreeDemoPlayNextIndex 31). Each played on every way out, and the scenario waited in them until it gave up
    # (2026-12-17). The waiting cutscene is dropped: on foot, one waiting can stop Mother Base's loading.
    on_foot = ""
    if code in ARRIVALS:
        x, y, z = ARRIVALS[code]
        on_foot = (f"gvars.mbFreeDemoPlayNextIndex = 0 local reserve = TppMain.ReservePlayerLoadingPosition "
                   f"TppMain.ReservePlayerLoadingPosition = function(...) TppMain.ReservePlayerLoadingPosition = reserve reserve(...) "
                   f"if vars.missionCode ~= {code} then return end "
                   f"TppPlayer.SetStartStatus(TppDefine.INITIAL_PLAYER_STATE.ON_FOOT) TppHelicopter.ResetMissionStartHelicopterRoute() "
                   f"TppPlayer.SetInitialPosition({{{x}, {y}, {z}}}, 0) TppPlayer.SetMissionStartPosition({{{x}, {y}, {z}}}, 0) end ")
    clear = (f'lua local ok, err = pcall(function() {on_foot}TppMission.ReserveMissionClear{{missionClearType = TppDefine.MISSION_CLEAR_TYPE.FROM_HELISPACE, nextMissionId = {code}}} end)'
             ' return tostring(ok) .. " " .. tostring(err)')
    # Each call in its own parentheses: mid-load they return nothing, and tostring() of nothing raises.
    state = 'lua vars.missionCode .. " " .. tostring((TppSequence.GetCurrentSequenceName())) .. " " .. tostring((TppMission.CheckMissionState()))'
    print(run([clear]), end="")
    # A mission clear rebuilds the game's script state for a frame or two, and a Lua call inside that killed the game
    # (0xC00000FF in ntdll, 2026-11-08). The wait commands run on the game's own thread, so they are safe there.
    run(["wait 90"])
    deadline = time.monotonic() + timeout
    asked = time.monotonic()
    while time.monotonic() < deadline:
        lines = run([f"lua {BOOT_STEP}", state]).splitlines()
        # Arrived: the cabin's mission and its sequence. Whether the game calls the mission state true there varies.
        if any(line.startswith(f"{code} Seq_Game_MainGame") for line in lines[-2:]):
            return

        # The game refuses a clear asked while it is still loading (after a travel): ask again, not too often.
        if time.monotonic() - asked > 10:
            run([clear])
            asked = time.monotonic()

        run(["wait 30"])

    raise TimeoutError(f"not in the cabin after {timeout} s: the game is at {lines[-1] if lines else 'nothing'}")


LOCATIONS = {"afgh": "afghanistan", "mafr": "africa", "mtbs": "motherbase"}


def state_of(folder):
    lines = (folder / "state.txt").read_text().splitlines()
    return dict(line.split("=", 1) for line in lines if "=" in line)


def case_folder(name=None):
    """A case of the player's game or the copy; the latest of both without a name."""
    folders = [game / LINK / "cases" for game in (PLAYER_GAME, AUTOMATION_GAME)]
    if name:
        found = [folder / name for folder in folders if (folder / name).is_dir()]
        if not found:
            raise SystemExit(f"no case {name}")
        return found[0]

    return max((case for folder in folders if folder.is_dir() for case in folder.iterdir() if (case / "state.txt").exists()), key=lambda case: case.stat().st_mtime)


def windows_powershell():
    """Its environment without PowerShell 7's module path, if that is what started this: with it Windows PowerShell
    finds no Get-FileHash, and launch.ps1 stops at its check of the player's files."""
    return {key: value for key, value in os.environ.items() if key.upper() != "PSMODULEPATH"}


UNREADABLE = Path("?")  # A running game whose path cannot be read: never the copy's, so it counts as the player's.


def running_games():
    """The path of every running mgsvtpp. One whose path PowerShell cannot read (an elevated game) is `UNREADABLE`.
    Raises OSError when the query fails or times out: that is not an answer of "no game"."""
    # `exit 0`: with no game running Get-Process leaves a failed status, which is an answer here and not an error.
    command = 'Get-Process mgsvtpp -ErrorAction SilentlyContinue | ForEach-Object { if ($_.Path) { $_.Path } else { "?" } }; exit 0'
    done = subprocess.run(["powershell", "-NoProfile", "-Command", command], capture_output=True, text=True, timeout=15)
    if done.returncode != 0 or done.stderr.strip():
        raise OSError("could not ask which games are running: " + done.stderr.strip())

    return [UNREADABLE if line.strip() == "?" else Path(line.strip()) for line in done.stdout.splitlines() if line.strip()]


def stop_automation_copy():
    """Stops the automation copy by its path, never another mgsvtpp: the player's game may be running."""
    escaped = str(AUTOMATION_GAME / "mgsvtpp.exe").replace("'", "''")
    subprocess.run(["powershell", "-NoProfile", "-Command",
        f"Get-Process mgsvtpp -ErrorAction SilentlyContinue | Where-Object {{ $_.Path -eq '{escaped}' }} | Stop-Process -Force; Start-Sleep -Seconds 4"],
        check=True)


def steam_running():
    """Whether Steam runs: the game cannot initialize SteamAPI without it, and sits on its error dialog instead."""
    try:
        asked = subprocess.run(["tasklist", "/FI", "IMAGENAME eq steam.exe"], capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.TimeoutExpired):
        return True  # A check that cannot answer must not stop a run

    # The same for a query that failed: only a query that ran and found nothing is an answer.
    if asked.returncode != 0 and not asked.stdout.strip():
        return True

    return "steam.exe" in asked.stdout.lower()


def restart_copy(ini):
    """A fresh automation copy on this checkout's build with `ini`'s settings. Never beside the player's game:
    launch.ps1 puts the player's files back as it ends, which would undo that game's saves."""
    if not steam_running():
        raise SystemExit("Steam is not running: start it and log in, then try again.")

    try:
        games = running_games()
    except (OSError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f"Cannot tell whether the player's game is running ({error}): not starting the copy.")
    if any(game.parent != AUTOMATION_GAME for game in games):
        raise SystemExit("The player's game is running (or one whose path cannot be read): close it first.")
    if games:
        stop_automation_copy()

    scripts = Path(__file__).resolve().parent
    subprocess.run(["powershell", "-NoProfile", "-File", str(scripts / "install.ps1"), "-Ini", str(ini)], check=True, env=windows_powershell())
    # With a console of its own, unseen: Windows PowerShell does not start in a detached process.
    with open(link() / "launch.log", "w") as log:
        subprocess.Popen(["powershell", "-NoProfile", "-File", str(scripts / "launch.ps1")], stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
            env=windows_powershell(), creationflags=subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP)
    # This launch made the copy, so the MCP server that asked may close it when the work is done: the marker is written
    # only here, with that server's name (its jobs inherit it), so another server leaves the copy alone.
    (link() / "mcp-owned").write_text(os.environ.get("PHANTOM_FX_MCP_OWNER", "mcp") + "\n", encoding="utf-8")


def go_back(state):
    """The running copy to where a case's player stood: its map and place, by way of the free roam a scenario's
    `via` names, where the way in matters. A story mission or a cutscene comes back as that place in the map's
    free roam, without what the mission or cutscene put there."""
    mission = int(state["mission"])
    here = int(run(["lua vars.missionCode"]).splitlines()[1])
    if "via" in state and here != MAPS[state["via"]]:
        if here in CABINS:
            cabin(MAPS["motherbase"])
        travel(state["via"])
        here = MAPS[state["via"]]

    if mission in CABINS:
        if here != mission:
            cabin(mission)
        return

    if here in CABINS:
        cabin(MAPS["motherbase"])
        here = MAPS["motherbase"]

    names = {code: name for name, code in MAPS.items()}
    name = names.get(mission) or LOCATIONS.get(state.get("location"))
    if not name:
        raise SystemExit(f"mission {mission} at {state.get('location')}: no map to go back to")
    if mission not in names or state.get("cutscene") == "true":
        print("A story mission or cutscene: the place comes back, what it put there does not.")

    # Out of the cabin before a travel: there the game reports the free roam's mission code while it sits in the cabin, and a
    # travel from it waits for a load that never comes (2026-11-08).
    playing = run([f"lua {BOOT_STEP}"]).splitlines()[-1].endswith(" playing")
    if here in CABINS or not playing:
        cabin(MAPS["motherbase"])
        here = MAPS["motherbase"]

    x, y, z = state["player"].split()
    # A travel asks for a load of the map the game is already in, and never completes. Within the map the player moves.
    if here == MAPS[name]:
        print(run([f"lua TppPlayer.Warp{{pos={{{x}, {y}, {z}}}, rotY=0}}"]), end="")
    else:
        travel(name, f"{x} {y} {z}")


def wait_for_scene(least=5000, timeout=90.0):
    """Until the game draws a scene again, after a warp or a travel: the scene holds models and the lights
    are lit. A modded player's save loads for many seconds, and a case recorded in that loading screen has
    nothing to read (a black frame)."""
    # Each poll is a boot step too: a warp ends in loading tips that wait for a button, and without one the game
    # sat in its loading screen for good (2026-11-07).
    deadline = time.monotonic() + timeout
    last = "nothing"
    while time.monotonic() < deadline:
        try:
            text = run([f"lua {BOOT_STEP}", "status"], timeout=30)
        except (TimeoutError, FileNotFoundError):
            time.sleep(1)
            continue

        lines = text.splitlines()
        last = lines[1] if len(lines) > 1 else last
        instances = re.search(r"the game's scene: (\d+) instances", text)
        lit = re.search(r"GPU: scene [\d.]+ ms, light ([\d.]+) ms", text)
        # The cabin holds far fewer instances than a free roam, and its sequence is Seq_Game_MainGame rather than free play.
        playing = last.endswith(" playing") or " Seq_Game_MainGame" in last
        if playing and instances and int(instances.group(1)) >= least and lit and float(lit.group(1)) >= 1.0:
            return

        time.sleep(1)

    raise TimeoutError(f"no scene after {timeout:.0f} s: the game is at {last}")


def record_at(state, name):
    """The running copy at a case's or a scenario's spot, recorded there as the case `name`."""
    go_back(state)
    # The cabin drawn and lit held 391 instances (2026-12-17): at 500 its scenario waited for good.
    wait_for_scene(least=200 if int(state.get("mission", 0)) in CABINS else 5000)
    weather = state.get("weather", "-1")
    sky = [f"clock {state['clock']}"] if "clock" in state else []
    sky.append("weather off" if weather.startswith("-1") else f"weather {weather}")
    run(sky + ["wait 120", f"camera {state['camera']}", "wait 60", "wait_scene", f"case {name}"])


def replay(name=None):
    """A fresh copy on this build back at a case, the case recorded again from there and compared."""
    global game_folder
    import case as report

    original = case_folder(name)
    game_folder = AUTOMATION_GAME
    restart_copy(original / "PhantomFX.ini")
    print(f"in the game after {boot():.1f} s", flush=True)
    again = f"{original.name}-replay"
    record_at(state_of(original), again)
    print(report.write(cases() / again))
    view = report.same_view(original, cases() / again)
    print(f"Back at the same view: {view[0]:.1f}% of the game's surfaces match, the eye {view[1]:.3f} m away." if view else "No comparison: a record is missing, or the render sizes differ.")


def load_scenarios():
    return json.loads(SCENARIOS.read_text(encoding="utf-8")) if SCENARIOS.exists() else []


def save_scenarios(scenarios):
    SCENARIOS.write_text(json.dumps(scenarios, indent=2) + "\n", encoding="utf-8")


def keep_baseline(name, folder):
    target = BASELINES / name
    target.mkdir(parents=True, exist_ok=True)
    for file in ("scene.bin", "traced.png"):
        shutil.copy2(folder / file, target / file)


def add_scenario(name, why, case_name=None):
    import case as report

    folder = case_folder(case_name)
    report.write(folder)
    state = state_of(folder)
    entry = {"name": name, "why": why, **{key: state[key] for key in PLACE if key in state}, "expect": json.loads((folder / "numbers.json").read_text())}
    scenarios = [scenario for scenario in load_scenarios() if scenario["name"] != name] + [entry]
    save_scenarios(scenarios)
    keep_baseline(name, folder)
    print(f"Scenario {name} from {folder.name}: {entry['expect']}")


def run_scenarios(names, accept):
    """Each scenario in turn in one fresh copy, with the player's settings: what is expected depends on them."""
    global game_folder
    import case as report

    scenarios = load_scenarios()
    unknown = [name for name in names if name not in {scenario["name"] for scenario in scenarios}]
    if unknown:
        raise SystemExit(f"no scenario named {", ".join(unknown)}; `fx.py scenarios` lists them")
    chosen = [scenario for scenario in scenarios if not names or scenario["name"] in names]
    run_name = time.strftime("run-%Y-%m-%d_%H-%M-%S")
    game_folder = AUTOMATION_GAME
    restart_copy(PLAYER_GAME / "PhantomFX.ini")
    print(f"in the game after {boot():.1f} s", flush=True)

    lines = [f"# Scenarios {run_name}", ""]
    failures = 0
    need_restart = False
    for scenario in chosen:
        name = scenario["name"]
        folder = cases() / f"{run_name}-{name}"
        problems = []
        # A game that died takes the rest with it unless it is started again: one crash must not end the run.
        if need_restart:
            try:
                restart_copy(PLAYER_GAME / "PhantomFX.ini")
                print(f"in the game again after {boot():.1f} s", flush=True)
                need_restart = False
            except (OSError, TimeoutError, GameGone, subprocess.CalledProcessError, SystemExit) as error:
                # Without a game the scenario would only wait out its timeouts: record it and go on.
                print(f"could not restart the copy: {error}", flush=True)
                problems.append(f"did not run, the copy did not start again: {error}")
                failures += 1
                lines += [f"- **{name}**: WORSE: {problems[-1]}", f"  {scenario['why']}", f"  {folder}", ""]
                print(f"{name}: WORSE: {problems[-1]}", flush=True)
                continue
        try:
            record_at(scenario, folder.name)
            report.write(folder)
            measured = json.loads((folder / "numbers.json").read_text())
            baseline = BASELINES / name
            view = report.same_view(baseline, folder) if (baseline / "scene.bin").exists() else None
            if view and (view[0] < report.LEAST_SAME_VIEW or view[1] > report.MOST_EYE_METRES):
                problems.append(f"did not reach the view: {view[0]:.0f}% of the surfaces match, the eye {view[1]:.2f} m away")
            if not accept:
                problems += report.worse(scenario["expect"], measured)
            if (baseline / "traced.png").exists():
                report.side_by_side(baseline / "traced.png", folder / "traced.png", folder / "before-after.png", ("expected", "this run"))
            if accept and not problems:
                scenario["expect"] = measured
                keep_baseline(name, folder)
            run(["release"])
        except GameGone as error:
            problems.append(f"did not run, the game exited or crashed: {error}")
            need_restart = True
        except (OSError, KeyError, ValueError, TimeoutError) as error:
            problems.append(f"did not run: {error}")

        failures += bool(problems)
        result = "accepted" if accept and not problems else "ok" if not problems else "WORSE: " + "; ".join(problems)
        lines += [f"- **{name}**: {result}", f"  {scenario['why']}", f"  {folder}", ""]
        print(f"{name}: {result}", flush=True)

    if accept:
        save_scenarios(scenarios)

    (cases() / f"{run_name}.md").write_text("\n".join(lines), encoding="utf-8")
    print(f"{len(chosen) - failures} of {len(chosen)} fine. Report: {cases() / run_name}.md")
    return failures


def main():
    arguments = take_copy_flag(sys.argv[1:])
    if not arguments:
        sys.exit(__doc__)

    command, *rest = arguments
    if command == "run":
        print(run(rest), end="")
    elif command == "status":
        print(run(["status"]), end="")
    elif command == "probe":
        pixels = [f"probe {rest[i]} {rest[i + 1]}" for i in range(0, len(rest), 2)]
        print(run(pixels), end="")
    elif command == "case":
        name = rest[0] if rest else time.strftime("%Y-%m-%d_%H-%M-%S")
        print(run([f"case {name}"]), end="")
        import case as report
        print(report.write(cases() / name))
    elif command == "replay":
        replay(rest[0] if rest else None)
    elif command == "scenario":
        add_scenario(*rest)
    elif command == "scenarios":
        names = [name for name in rest if name != "--accept"]
        sys.exit(1 if run_scenarios(names, "--accept" in rest) else 0)
    elif command == "png":
        print(png(*rest))
    elif command == "diff":
        diff(*rest)
    elif command == "travel":
        travel(rest[0])
    elif command == "pad":
        print("pressed pad " + (rest[0] if rest else "a"))
        press_pad(rest[0] if rest else "a")
    elif command in ("show", "hide"):
        moved = view(command == "show")
        print(("on screen" if command == "show" else "off screen") if moved else "no game window")
    elif command == "weather":
        print(weather(*rest))
    elif command == "clock":
        print(time_of_day(float(rest[0]) if rest and rest[0] != "run" else None, "run" in rest))
    elif command == "boot":
        print(f"in the game after {boot():.1f} s")
    elif command == "acc":
        cabin()
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()


