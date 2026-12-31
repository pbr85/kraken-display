# LVGL ships its demos outside the src/ directory its library.json points at,
# so PlatformIO's dependency finder never compiles them and lv_demo_benchmark
# fails to link. Add that tree to the build explicitly.
#
# Only pulled in by the benchmark environment; the normal m20 build has no use
# for it and should not pay the flash for it.
import os

Import("env")

libdeps = env.subst("$PROJECT_LIBDEPS_DIR")
demos = os.path.join(libdeps, env.subst("$PIOENV"), "lvgl", "demos")
if os.path.isdir(demos):
    # The demo assets include <lvgl/lvgl.h>, so the directory *containing* the
    # lvgl package has to be on the include path, not just the package itself.
    env.Append(CPPPATH=[os.path.join(libdeps, env.subst("$PIOENV"))])
    env.BuildSources(os.path.join("$BUILD_DIR", "lvgl_demos"), demos)
else:
    print("lvgl_demos.py: %s not found, benchmark will not link" % demos)
