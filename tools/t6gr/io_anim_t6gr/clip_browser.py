"""Search SEAnim clips by filename and by the selected recorded skeleton."""
import io
import hashlib
import json
import mmap
import os
import stat
import struct
import tempfile
import time
from dataclasses import dataclass
from functools import lru_cache

import bpy
from bpy.props import BoolProperty, IntProperty, StringProperty

from . import game_clip


@dataclass(slots=True)
class Clip:
    relative: str
    bones: frozenset = frozenset()
    keyed: frozenset = frozenset()
    delta: bool = False
    problem: str = ''


def cache_path(folder):
    digest = hashlib.sha256(os.fsencode(os.path.normcase(folder))).hexdigest()[:24]
    return os.path.join(tempfile.gettempdir(), 't6gr-seanim-v1-' + digest + '.json')


def load_cache(path):
    try:
        with open(path, encoding='utf-8') as stream:
            if os.fstat(stream.fileno()).st_size > 32 * 1024 * 1024:
                return {}
            signatures, records = json.load(stream)
        sets = [frozenset(names) for names in signatures]
        return {name: (stamp, size, Clip(name, sets[bones], sets[keyed], delta, problem))
                for name, stamp, size, bones, keyed, delta, problem in records}
    except (OSError, ValueError, KeyError, IndexError, TypeError):
        return {}


def save_cache(path, records):
    # Atomic replacement also lets two Blender sessions scan the same library.
    signatures = {}
    rows = []
    for stamp, size, clip in records:
        rows.append([clip.relative, stamp, size, signatures.setdefault(clip.bones, len(signatures)),
                     signatures.setdefault(clip.keyed, len(signatures)), clip.delta, clip.problem])
    tmp = None
    try:
        with tempfile.NamedTemporaryFile('w', dir=os.path.dirname(path), delete=False, encoding='utf-8') as stream:
            tmp = stream.name
            json.dump(([sorted(names) for names in signatures], rows), stream, separators=(',', ':'))
        os.replace(tmp, path)
    except OSError:
        pass  # A read-only or full cache directory still supports a full scan.
    finally:
        if tmp and os.path.exists(tmp):
            try:
                os.unlink(tmp)
            except OSError:
                pass


def inspect_clip(path, relative, fmt, signatures):
    # Map one clip at a time. Read the names and channel counts; skip key values.
    with open(path, 'rb') as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as data:
        prefix = io.BytesIO(data[:36])
        fmt.Info(prefix)
        header = fmt.Header(prefix)
        pos = prefix.tell()
        names = []
        if not header.dataPresenceFlags & fmt.SEANIM_PRESENCE_FLAGS.SEANIM_PRESENCE_BONE:
            raise ValueError('No bone animation')
        for _ in range(header.boneCount):
            end = data.find(b'\0', pos, min(len(data), pos + 1024 * 1024 + 1))
            if end < 0:
                raise ValueError('Invalid bone name')
            names.append(data[pos:end].decode('utf-8').lower())
            pos = end + 1
        mod_data = struct.Struct('<' + fmt.Bone_t(header).char + 'B')
        modifiers = []
        for _ in range(header.boneAnimModifierCount):
            idx, mod = mod_data.unpack_from(data, pos)
            if idx >= len(names):
                raise ValueError('Invalid bone modifier')
            modifiers.append(mod)
            pos += mod_data.size
        game_clip.validate_clip_header(header, modifiers, fmt)
        count = struct.Struct('<' + fmt.Frame_t(header).char)
        precision = fmt.Precision_t(header).size
        strides = [count.size + n * precision for bit, n in ((1, 3), (2, 4), (4, 3))
                   if header.dataPresenceFlags & bit]
        keyed = set()
        for name in names:
            pos += 1  # per-bone flags
            for stride in strides:
                keys = count.unpack_from(data, pos)[0]
                pos += count.size + keys * stride
                if keys:
                    keyed.add(name)
            if pos > len(data):
                raise ValueError('Incomplete bone keys')
        bones, keyed = frozenset(names), frozenset(keyed)
        return Clip(relative, signatures.setdefault(bones, bones), signatures.setdefault(keyed, keyed),
                    header.animType == fmt.SEANIM_TYPE.SEANIM_TYPE_DELTA)


def entries(folder):
    """Yield between directory entries, including files that are skipped."""
    todo = [folder]
    while todo:
        directory = todo.pop()
        try:
            with os.scandir(directory) as files:
                for item in files:
                    try:
                        if item.is_dir(follow_symlinks=False):
                            if not (getattr(item.stat(follow_symlinks=False), 'st_file_attributes', 0)
                                    & stat.FILE_ATTRIBUTE_REPARSE_POINT):
                                todo.append(item.path)
                        elif item.name.lower().endswith('.seanim') and item.is_file(follow_symlinks=False):
                            yield item
                    except OSError:
                        pass
                    yield None
        except OSError:
            if directory == folder:
                raise


class Library:
    def __init__(self):
        self.folder = ''
        self.clips = []
        self.scan = None
        self.status = ''
        self.revision = 0
        self.last_redraw = 0.0

    def cancel(self):
        if self.scan is not None:
            self.scan.close()
            self.scan = None
            self.status = 'Scan stopped'

    def scan_folder(self, folder, fmt):
        signatures = {}
        cache = cache_path(folder)
        saved = load_cache(cache)
        records = []
        for item in entries(folder):
            if item:
                relative = os.path.relpath(item.path, folder)
                try:
                    stat_result = item.stat(follow_symlinks=False)
                    stamp, size = stat_result.st_mtime_ns, stat_result.st_size
                    cached = saved.get(relative)
                    if cached and cached[:2] == (stamp, size):
                        clip = cached[2]
                    else:
                        try:
                            clip = inspect_clip(item.path, relative, fmt, signatures)
                        except (ValueError, IndexError, OverflowError, struct.error) as exc:
                            clip = Clip(relative, problem=str(exc))
                    records.append((stamp, size, clip))
                except OSError as exc:
                    clip = Clip(relative, problem=str(exc))
                self.clips.append(clip)
            yield
        save_cache(cache, records)

    def start(self, folder, fmt):
        self.cancel()
        self.clips.clear()
        self.folder = folder
        self.status = ''
        self.revision += 1
        self.scan = self.scan_folder(folder, fmt)

    def step(self):
        if self.scan is None:
            return None
        deadline = time.monotonic() + 0.012
        size = len(self.clips)
        try:
            while time.monotonic() < deadline:
                next(self.scan)
        except StopIteration:
            self.scan = None
        except OSError as exc:
            self.status = str(exc)
            self.scan = None
        if size != len(self.clips):
            self.revision += 1
        return 0.02 if self.scan is not None else None


_library = Library()
_PAGE = 6


@lru_cache(maxsize=1)
def matches(revision, query, compatible_only, bones, roots, delta_root):
    # Many files use exactly the same bone set. Evaluate each skeleton once per search.
    decisions = {}
    found = []
    words = query.lower().split()
    for clip in _library.clips:
        if any(word not in clip.relative.lower() for word in words):
            continue
        key = clip.bones, clip.keyed, clip.delta
        if clip.problem:
            reason = clip.problem
        elif key in decisions:
            reason = decisions[key]
        else:
            required = clip.bones
            animated = clip.keyed
            if clip.delta and '' in required and delta_root:
                required = (required - {''}) | {delta_root}
                if '' in animated:
                    animated = (animated - {''}) | {delta_root}
            missing = required - bones
            reason = ''
            if missing:
                reason = f'{len(missing)} missing bones: ' + ', '.join(sorted(missing)[:3])
            elif not (animated - roots):
                reason = 'No animated channels with this root motion setting'
            decisions[key] = reason
        if not compatible_only or not reason:
            found.append((clip.relative, reason))
    found.sort(key=lambda item: item[0].lower())
    return found


def redraw():
    for wm in bpy.data.window_managers:
        for window in wm.windows:
            for area in window.screen.areas:
                if area.type == 'VIEW_3D':
                    area.tag_redraw()


def scan_tick():
    delay = _library.step()
    now = time.monotonic()
    if delay is None or now - _library.last_redraw >= 0.2:
        _library.last_redraw = now
        redraw()
    return delay


class T6GR_ClipPreferences(bpy.types.AddonPreferences):
    bl_idname = __package__
    animation_library: StringProperty(name='SEAnim folder', subtype='DIR_PATH')

    def draw(self, context):
        self.layout.prop(self, 'animation_library')


class T6GR_OT_scan_clips(bpy.types.Operator):
    bl_idname = 't6gr.scan_clips'
    bl_label = 'Scan Animation Library'
    bl_description = 'Index SEAnim filenames, keyed channels and bone names in this folder and its subfolders'

    def execute(self, context):
        if 'io_anim_seanim' not in context.preferences.addons:
            self.report({'ERROR'}, 'Enable SEAnim Support 0.5.1 or newer')
            return {'CANCELLED'}
        from io_anim_seanim import seanim
        folder = bpy.path.abspath(context.preferences.addons[__package__].preferences.animation_library)
        if not folder or not os.path.isdir(folder):
            self.report({'ERROR'}, 'Choose a folder containing SEAnim exports')
            return {'CANCELLED'}
        _library.start(os.path.normpath(folder), seanim)
        if not bpy.app.timers.is_registered(scan_tick):
            bpy.app.timers.register(scan_tick, persistent=True)
        return {'FINISHED'}


class T6GR_OT_stop_scan(bpy.types.Operator):
    bl_idname = 't6gr.stop_clip_scan'
    bl_label = 'Stop Scan'

    def execute(self, context):
        _library.cancel()
        redraw()
        return {'FINISHED'}


def reset_page(self, context):
    self.page = 0


class T6GR_ClipSearch(bpy.types.PropertyGroup):
    query: StringProperty(name='Search animations', options={'TEXTEDIT_UPDATE','SKIP_SAVE'}, update=reset_page)
    compatible_only: BoolProperty(name='Compatible only', default=True, update=reset_page, options={'SKIP_SAVE'})
    keep_root: BoolProperty(name='Keep recorded root motion', default=True, update=reset_page, options={'SKIP_SAVE'})
    page: IntProperty(default=0, min=0, options={'SKIP_SAVE'})


class T6GR_OT_clip_page(bpy.types.Operator):
    bl_idname = 't6gr.clip_library_page'
    bl_label = 'Change Page'
    page: IntProperty(min=0)

    def execute(self, context):
        context.window_manager.t6gr_clip_search.page = self.page
        return {'FINISHED'}


class T6GR_PT_clip_library(bpy.types.Panel):
    bl_label = 'Animation Library'
    bl_idname = 'T6GR_PT_clip_library'
    bl_parent_id = 'T6GR_PT_animation'
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = 'T6GR'
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout = self.layout
        rig = game_clip.active_rig(context)
        if not rig:
            layout.label(text='Select a recorded rig or its mesh')
            return
        prefs = context.preferences.addons[__package__].preferences
        layout.prop(prefs, 'animation_library', text='Folder')
        folder = os.path.normpath(bpy.path.abspath(prefs.animation_library))
        current = folder == _library.folder
        row = layout.row(align=True)
        row.operator('t6gr.scan_clips', text='Refresh' if current else 'Scan Folder', icon='FILE_REFRESH')
        if _library.scan is not None:
            row.operator('t6gr.stop_clip_scan', text='Stop', icon='CANCEL')
        if not current:
            return
        if _library.status:
            layout.label(text=_library.status, icon='INFO')
        if 'io_anim_seanim' not in context.preferences.addons:
            layout.label(text='Enable SEAnim Support', icon='INFO')
            return
        from io_anim_seanim.import_seanim import DeltaRootBones
        state = context.window_manager.t6gr_clip_search
        layout.prop(state, 'query', text='Search', icon='VIEWZOOM')
        layout.prop(state, 'compatible_only')
        layout.prop(state, 'keep_root')
        bones = frozenset(b.name.lower() for b in rig.data.bones)
        roots = frozenset(b.name.lower() for b in rig.data.bones if not b.parent) if state.keep_root else frozenset()
        delta_root = next((name for name in DeltaRootBones if name in bones), '')
        results = matches(_library.revision, state.query, state.compatible_only, bones, roots, delta_root)
        layout.label(text=f'{"Scanning · " if _library.scan is not None else ""}{len(results):,} matches / {len(_library.clips):,} clips')
        pages = (len(results) + _PAGE - 1) // _PAGE
        page = min(state.page, max(0, pages - 1))
        for relative, reason in results[page * _PAGE:(page + 1) * _PAGE]:
            row = layout.row()
            row.enabled = not reason
            op = row.operator('t6gr.add_game_clip', text=os.path.splitext(relative)[0], icon='ADD')
            op.filepath = os.path.join(folder, relative)
            op.keep_root = state.keep_root
            if reason:
                layout.label(text=reason, icon='INFO')
        if pages > 1:
            row = layout.row(align=True)
            for dest, icon in ((page - 1, 'TRIA_LEFT'), (page + 1, 'TRIA_RIGHT')):
                control = row.row(align=True)
                control.enabled = 0 <= dest < pages
                control.operator('t6gr.clip_library_page', text='', icon=icon).page = max(0, dest)
                if dest < page:
                    row.label(text=f'{page + 1} / {pages}')


_CLASSES = (T6GR_ClipPreferences, T6GR_ClipSearch, T6GR_OT_scan_clips, T6GR_OT_stop_scan,
            T6GR_OT_clip_page, T6GR_PT_clip_library)


def register():
    for cls in _CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.WindowManager.t6gr_clip_search = bpy.props.PointerProperty(type=T6GR_ClipSearch)


def unregister():
    if bpy.app.timers.is_registered(scan_tick):
        bpy.app.timers.unregister(scan_tick)
    _library.cancel()
    _library.clips.clear()
    _library.folder = ''
    _library.revision += 1
    matches.cache_clear()
    del bpy.types.WindowManager.t6gr_clip_search
    for cls in reversed(_CLASSES):
        bpy.utils.unregister_class(cls)

