# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTIBILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <http://www.gnu.org/licenses/>.

bl_info = {
    "name" : "C2M Map Importer",
    "author" : "SHEILAN",
    "description" : "Import C2M Files",
    "blender" : (5, 2, 2),
    "version" : (0, 3, 15),
    "location" : "File > Import",
    "warning" : "",
    "category" : "Import-Export"
}

import os
import bpy
import importlib
import sys

# Also release classes if the package is explicitly reloaded while enabled.
if globals().get('_registered_classes'):
    unregister()


def _load_module(relative_name):
    name = __name__ + relative_name
    if name in sys.modules:
        return importlib.reload(sys.modules[name])
    return importlib.import_module(relative_name, __name__)


# Blender reloads the package entry point after installing an update, but
# retains imported child modules. Refresh helpers before reloading operators
# so a newly added class cannot be hidden by a previous version's cache.
for _name in tuple(sys.modules):
    if _name.startswith(__name__ + '.materials.'):
        _module = sys.modules[_name]
        if getattr(_module, '__file__', None):
            importlib.reload(_module)
version = _load_module('.version')
diagnostics = _load_module('.diagnostics')
instances = _load_module('.instances')
server_runtime = _load_module('.server_runtime')
native_frame_recovery = _load_module('.native_frame_recovery')
binary_reader = _load_module('.reader.BinaryReader')
map_reader = _load_module('.reader.C2MReader')
c2m_import = _load_module('.c2m_import')
c2m_operators = _load_module('.c2m_operators')
c2m_panel = _load_module('.c2m_panel')

_CLASSES = (
    c2m_operators.WMFileSelector,
    c2m_operators.SHEILAN_PROPERTIES,
    c2m_operators.C2MExportFBX,
    c2m_operators.C2M_RepairOctaneColors,
    c2m_operators.C2M_RepairOctaneInstances,
    c2m_operators.C2M_ImportFile,
    c2m_panel.C2M_PT_Panel,
)
_registered_classes = []
_menu_registered = False


def register():
    global _menu_registered
    if _registered_classes:
        unregister()
    try:
        for cls in _CLASSES:
            bpy.utils.register_class(cls)
            _registered_classes.append(cls)
        bpy.types.Scene.sheilan_tools = bpy.props.PointerProperty(
            type=c2m_operators.SHEILAN_PROPERTIES)
        bpy.types.TOPBAR_MT_file_import.append(c2m_operators.import_c2m_menu)
        _menu_registered = True
        bpy.utils.register_preset_path(os.path.dirname(__file__))
        server_runtime.register()
        native_frame_recovery.register_optional()
    except Exception:
        unregister()
        raise


def unregister():
    native_frame_recovery.uninstall()
    server_runtime.unregister()
    bpy.utils.unregister_preset_path(os.path.dirname(__file__))
    global _menu_registered
    if _menu_registered:
        bpy.types.TOPBAR_MT_file_import.remove(c2m_operators.import_c2m_menu)
        _menu_registered = False
    if hasattr(bpy.types.Scene, 'sheilan_tools'):
        del bpy.types.Scene.sheilan_tools
    for cls in reversed(_registered_classes):
        bpy.utils.unregister_class(cls)
    _registered_classes.clear()

if __name__=="__main__":
    register()


