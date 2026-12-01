import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import tempfile
import zipfile

root = Path(__file__).resolve().parents[1]
extension = "dylib" if sys.platform == "darwin" else "dll" if os.name == "nt" else "so"
core = root / "system" / f"ami9000.{extension}"
rom = root / "system" / "kick34005.A500"
if not core.is_file() or not rom.is_file():
    raise SystemExit("Real-core replay test requires system/ami9000 and kick34005.A500")

binary = root / ("e9k-debugger.exe" if os.name == "nt" else "e9k-debugger")
normal_config = Path.home() / ".e9k-debugger.cfg"
def config_digest():
    return hashlib.sha256(normal_config.read_bytes()).digest() if normal_config.exists() else None

before_config = config_digest()
for mode in ("same-platform", "packaged-system", "local-fallback"):
    with tempfile.TemporaryDirectory(prefix="e9k-repack-cli-") as folder:
        work = Path(folder)
        package = work / "repack.zip"
        uae = ("nr_floppies=1\nfloppy0=media/game.adf\n"
               "kickstart_rom_file=system/kick34005.A500\n"
               "puae_model=A500\npuae_cpu_compatibility=exact\npuae_floppy_speed=0\n")
        with zipfile.ZipFile(package, "w", zipfile.ZIP_DEFLATED, strict_timestamps=False) as archive:
            archive.writestr("session.uae", uae)
            archive.writestr("original.uae", uae)
            archive.writestr("debugger-original.cfg", "comp.config.amiga.rom=/old/machine/game.uae\n"
                              "comp.config.amiga.bios=/missing/bios\n"
                              "comp.config.amiga.saves=/missing/saves\n"
                              "comp.config.amiga.source=/missing/source\n"
                              "comp.config.amiga.audio_enabled=0\n")
            archive.writestr("inputs.e9k", "E9K_INPUT_V1\nF 1 J 0 0 1\nF 2 J 0 0 0\n")
            archive.writestr("README.txt", "Engine9000 repack package v1\nExport frame: 5\n")
            if mode == "same-platform":
                archive.write(core, f"core/{core.name}")
            else:
                foreign_extension = "dylib" if extension == "dll" else "dll"
                archive.writestr(f"core/ami9000.{foreign_extension}", "foreign platform core")
                if mode == "packaged-system":
                    archive.write(core, f"system/{core.name}")
            archive.write(rom, "system/kick34005.A500")
            archive.write(root / "tests/amiga/config/config.adf", "media/game.adf")
        before_zip = hashlib.sha256(package.read_bytes()).digest()
        elsewhere = work / "unrelated directory"
        elsewhere.mkdir()
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", UBSAN_OPTIONS="halt_on_error=1")
        log = work / "replay.log"
        with log.open("w") as stream:
            process = subprocess.Popen([str(binary), f"--repack={package}", "--headless", "--no-opengl"],
                                       cwd=elsewhere, env=env, stdout=stream, stderr=subprocess.STDOUT)
            try:
                deadline = time.monotonic() + 60
                while "repack: playback paused at frame 5" not in log.read_text():
                    if process.poll() is not None or time.monotonic() >= deadline:
                        raise AssertionError("Replay did not pause:\n" + log.read_text())
                    time.sleep(0.05)
                time.sleep(0.25)
                assert process.poll() is None, "Replay exited instead of staying open for inspection"
                assert log.read_text().count("repack: playback paused at frame 5") == 1
                process.terminate()
                process.wait(timeout=20)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()
        output = log.read_text()
        if mode == "packaged-system":
            assert "using matching core from packaged system:" in output
        elif mode == "local-fallback":
            assert f"using local core: {core}" in output
        else:
            assert "using local core:" not in output
            assert "using matching core from packaged system:" not in output
        match = re.search(r"repack: temporary session: (.+)", output)
        assert match and not Path(match.group(1)).exists(), "Temporary extraction was not removed"
        assert hashlib.sha256(package.read_bytes()).digest() == before_zip
        assert config_digest() == before_config, "Normal debugger configuration changed"
        for argument in ["--repack=", f"--repack={work / 'missing.zip'}"]:
            bad = subprocess.run([str(binary), argument, "--headless"], cwd=elsewhere,
                                 env=env, capture_output=True, text=True, timeout=20)
            assert bad.returncode != 0
print("repack_cli_test: passed (real core, relocated media, paused endpoint, cleanup, unchanged config/ZIP)")
