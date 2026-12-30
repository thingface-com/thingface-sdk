# The step of PlatformIO that generates the code of a schema (`format` 2), run by the library itself (library.json,
# build.extraScript) before anything compiles: with a casa.json in the project's folder, src/casa.h, web/casa.js and
# web/casa.d.ts are up to date in every build, and platformio.ini needs nothing besides lib_deps. A refused schema stops the
# build. A project with no schema is left alone. What it does is in devui_build.py, beside this file. In platformio.ini, only
# for who needs to say it:
#     custom_devui_schema = outra/casa.json     the schema, when it is not in the project's folder nor in src/
#     custom_devui_web = ../pagina              the page's folder, when it is not web/
#     custom_devui_pack = --product casa        the options of `devui pack`, for a page that goes in the firmware
import os
import subprocess
import sys

Import("env", "pio_lib_builder")  # noqa: F821 (SCons)


def schema():
    command = [env.subst("$PYTHONEXE"), "-B", os.path.join(pio_lib_builder.path, "extras", "devui", "devui_build.py")]  # noqa: F821
    for name, value in (("project", env.subst("$PROJECT_DIR")), ("src", env.subst("$PROJECT_SRC_DIR")),  # noqa: F821
                        ("include", env.subst("$PROJECT_INCLUDE_DIR")),  # noqa: F821
                        *((n, env.GetProjectOption("custom_devui_" + n, "")) for n in ("schema", "web", "pack"))):  # noqa: F821
        if value:
            command.append(f"--{name}={value.strip()}")
    r = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")
    sys.stdout.write(r.stdout)
    sys.stdout.flush()
    sys.stderr.write(r.stderr)
    if r.returncode != 0:
        env.Exit(1)  # noqa: F821


if not env.GetOption("clean"):  # noqa: F821
    schema()
