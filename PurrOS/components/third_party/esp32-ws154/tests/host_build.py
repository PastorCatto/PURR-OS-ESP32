"""Compile and run a C test against this module's sources and tests/host_fakes."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
FAKES = ROOT / 'tests/host_fakes'
COMPONENTS = ROOT / 'components'
INCLUDES = [FAKES, COMPONENTS / 'ssd1681_fast', COMPONENTS / 'ssd1681_fast/include',
            COMPONENTS / 'epd_fast', COMPONENTS / 'epd_fast/include',
            COMPONENTS / 'game_audio', COMPONENTS / 'game_audio/include', COMPONENTS / 'ws154_pins/include',
            COMPONENTS / 'ws154_power/include']
LIBRARY_FAKES = ['host_gpio.c', 'host_heap.c', 'host_log.c', 'host_nvs.c', 'host_reset.c', 'host_rtos.c', 'host_spi.c',
                 'host_ssd1681.c', 'fake_usb_detect.c']


def module_path(name):
    return next(d / name for d in (COMPONENTS / 'epd_fast', COMPONENTS / 'ssd1681_fast', COMPONENTS / 'game_audio', COMPONENTS / 'ws154_power') if (d / name).exists())


def run(test_source, modules=(), fakes=(), optimize='-O1', scenarios=((),)):
    """Build test_source with components/<module> and tests/host_fakes/<fake> sources, then run it.

    modules: file names under a component directory, compiled as separate translation units.
    fakes: extra fake file names under tests/host_fakes.
    A test may instead #include a component .c file to reach its static state.
    scenarios: argument lists; the binary runs once per list so each run starts
    with fresh static state, and with an empty directory named by $HOST_TEST_DIR.
    """
    with tempfile.TemporaryDirectory(prefix='host-test-') as directory:
        work = Path(directory)
        (work / 'test.c').write_text(test_source)
        sources = [work / 'test.c', *(module_path(m) for m in modules), *(FAKES / f for f in (*LIBRARY_FAKES, *fakes))]
        includes = [f'-I{p}' for p in INCLUDES]
        compile_ = subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', optimize,
                                   *includes, *map(str, sources), '-o', str(work / 'test'), '-lm'])
        if compile_.returncode: sys.exit('host test failed to compile')
        for index, arguments in enumerate(scenarios):
            scratch = work / f'scratch{index}'
            scratch.mkdir()
            result = subprocess.run([str(work / 'test'), *arguments], timeout=120,
                                    env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'HOST_TEST_DIR': str(scratch)})
            if result.returncode: sys.exit(f'host test {" ".join(arguments) or "run"} failed ({result.returncode})')
