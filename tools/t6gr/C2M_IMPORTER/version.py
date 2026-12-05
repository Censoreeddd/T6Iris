"""Interface version derived from Blender-readable package metadata."""
from . import bl_info

VERSION = bl_info['version']
VERSION_LABEL = '.'.join(map(str, VERSION))
