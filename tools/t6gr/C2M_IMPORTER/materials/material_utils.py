"""Source identity, texture lookup and reporting shared by C2M material paths."""

import hashlib
import json
import os
from contextlib import nullcontext

import bpy


def record(diagnostics, category, message, **context):
    if diagnostics is None:
        return
    if hasattr(diagnostics, 'record'):
        diagnostics.record(category, message, **context)
    elif hasattr(diagnostics, 'append'):
        diagnostics.append(dict(category=category, message=message, **context))


def measure(profiler, name):
    return profiler.measure(name) if profiler is not None else nullcontext()


def uv_name(source_name):
    """Stable UTF-8-safe name within Blender's 63-byte attribute name limit."""
    if len(source_name.encode('utf-8')) <= 63:
        return source_name
    return 'c2m_uv_' + hashlib.sha256(source_name.encode('utf-8')).hexdigest()[:24]


class TextureResolver:
    """One directory index and role-specific image cache for one import."""

    extensions = ('.tga', '.png', '.dds', '.tif', '.tiff', '.exr')

    def __init__(self, directory):
        self.directory = os.path.abspath(directory) if directory else ''
        self.index = {}
        self.paths = {}
        self.file_signatures = {}
        self.image_file_signatures = {}
        self.images = {}
        self.materials = {}
        try:
            with os.scandir(self.directory) as entries:
                self.index = {e.name.casefold(): e.path for e in entries if e.is_file()}
        except OSError:
            pass
        for image in bpy.data.images:
            key = image.get('c2m_image_key')
            if key:
                self.images[key] = image
        for material in bpy.data.materials:
            key = material.get('c2m_material_cache_key')
            if key:
                self.materials[key] = material

    def resolve(self, name):
        if name not in self.paths:
            extension = os.path.splitext(name)[1].casefold()
            candidates = [name] if extension in self.extensions else [name] + [name + ext for ext in self.extensions]
            path = next((self.index.get(candidate.casefold()) for candidate in candidates
                         if candidate.casefold() in self.index), None)
            self.paths[name] = os.path.abspath(path) if path else None
        return self.paths[name]

    def signature(self, name):
        if name not in self.file_signatures:
            path = self.resolve(name)
            try:
                stat = os.stat(path) if path else None
                self.file_signatures[name] = [path, stat.st_size, stat.st_mtime_ns] if stat else [None]
            except OSError:
                self.file_signatures[name] = [None]
        return self.file_signatures[name]


_resolvers = {}


def begin_import(images_path):
    resolver = TextureResolver(images_path)
    _resolvers[resolver.directory] = resolver
    return resolver


def get_resolver(images_path):
    key = os.path.abspath(images_path) if images_path else ''
    return _resolvers.get(key) or begin_import(images_path)


def source_signature(materials, renderer, images_path, normal_y, options=None, vertex_color_name=''):
    options = options or {}
    resolver = options.get('resolver') or get_resolver(images_path)
    payload = {
        'schema': 4, 'renderer': renderer, 'directory': resolver.directory,
        'source': options.get('source_id', resolver.directory), 'game': options.get('game', ''),
        'normal_y': normal_y, 'vertex_attribute': vertex_color_name,
        'options': {k: v for k, v in options.items() if k != 'resolver'},
        'materials': [dict(name=m.Name, techset=m.TechSet, sort_key=m.SortKey,
                           settings=m.Settings,
                           textures=[(t.Name, t.TexType, resolver.signature(t.Name)) for t in m.Textures])
                      for m in materials],
    }
    return hashlib.sha256(json.dumps(payload, sort_keys=True, default=str).encode('utf-8')).hexdigest()


def load_blender_image(path, role, resolver):
    """Never change the color space of an image shared with another role."""
    absolute = os.path.normcase(os.path.abspath(path))
    if absolute not in resolver.image_file_signatures:
        stat = os.stat(path)
        resolver.image_file_signatures[absolute] = '%s|%s' % (stat.st_size, stat.st_mtime_ns)
    key = absolute + '|' + role + '|' + resolver.image_file_signatures[absolute]
    image = resolver.images.get(key)
    if image is None:
        image = bpy.data.images.load(filepath=path, check_existing=False)
        image.colorspace_settings.name = 'sRGB' if role == 'COLOR' else 'Non-Color'
        image.alpha_mode = 'CHANNEL_PACKED'
        image['c2m_image_key'] = key
        resolver.images[key] = image
    return image
