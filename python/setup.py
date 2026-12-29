# setuptools shim, only for the per-platform wheels (build_wheel.py). The package metadata is all in pyproject.toml.
# With BASISU_PY_BINARY_WHEEL=1 the wheel is marked as containing extension modules, so it gets a cpXY-cpXY-<platform> tag and
# Root-Is-Purelib: false. The native modules are prebuilt by CMake (build_wheel.py), not by setuptools. Without it (the default) the
# build is unchanged: one py3-none-any wheel.
import os
from setuptools import setup
from setuptools.dist import Distribution


class BinaryDistribution(Distribution):
    def has_ext_modules(self):
        return True


setup(distclass=BinaryDistribution if os.environ.get("BASISU_PY_BINARY_WHEEL", "") not in ("", "0") else Distribution)
