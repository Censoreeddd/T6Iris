"""C2M v2 adapter, preserving the importer v1 scene/material interface.

Coordinates remain in source COD units. Conversion belongs to createMap.
"""
import math
import re
import struct
import io
from types import SimpleNamespace as Record

GAMES = ('modern_warfare', 'world_at_war', 'modern_warfare_2', 'black_ops',
         'modern_warfare_3', 'black_ops_2', 'future_warfare', 'ghosts',
         'advanced_warfare', 'online', 'black_ops_3', 'modern_warfare_rm',
         'infinite_warfare', 'world_war_2', 'black_ops_4', 'modern_warfare_4',
         'modern_warfare_2_rm', 'black_ops_5', 'vanguard', 'modern_warfare_5',
         'modern_warfare_6', 'black_ops_6', 'black_ops_7', 'warzone_mobile')


class Reader:
    def __init__(self, stream):
        self.stream = stream
        here = stream.tell()
        stream.seek(0, 2)
        self.end = self.limit = stream.tell()
        stream.seek(here)

    def read(self, size):
        if size < 0 or self.stream.tell() + size > self.limit:
            raise ValueError('Truncated C2M v2 section at byte %d' % self.stream.tell())
        data = self.stream.read(size)
        if len(data) != size:
            raise EOFError('Truncated C2M v2 data')
        return data

    def unpack(self, fmt):
        return struct.unpack('<' + fmt, self.read(struct.calcsize('<' + fmt)))

    def one(self, fmt):
        return self.unpack(fmt)[0]

    def string(self):
        # C2M uses BinaryWriter length-prefixed strings including a trailing NUL.
        size = shift = 0
        for _ in range(5):
            byte = self.one('B')
            size |= (byte & 127) << shift
            if byte < 128:
                return self.read(size).decode('utf-8').rstrip('\0')
            shift += 7
        raise ValueError('Invalid C2M string length')

    def count(self, minimum=1):
        count = self.one('I')
        if count > (self.limit - self.stream.tell()) // minimum:
            raise ValueError('Invalid C2M record count at byte %d' % self.stream.tell())
        return count

    def section(self, offset, end):
        self.stream.seek(offset)
        self.limit = end

    def finish(self, section):
        if self.stream.tell() != self.limit:
            raise ValueError('C2M v2 %s section did not end at its declared boundary' % section)


def surface(r):
    name = r.string()
    draw = r.one('Q')
    uv_count, count = r.unpack('BB')
    materials = list(r.unpack('H' * count))
    faces = [r.unpack('III') for _ in range(r.count(12))]
    return Record(Name=name, DrawSurf=draw, UVCount=uv_count, Materials=materials, Faces=faces)


def mesh_data(r, name='', is_model=False, lod=False):
    vertices, surfaces, face_count = r.unpack('III')
    lod_count = 0 if lod else r.one('I')
    distance = r.one('f')
    if vertices > (r.limit-r.stream.tell()) // 32:
        raise ValueError('Invalid C2M v2 vertex count')
    obj = Record(Name=name, IS_XMODEL=is_model, Vertices=[], Normals=[], UVs=[],
                 Colors=[], Surfaces=[], LODs=[], LODDistance=distance)
    obj.Vertices = [r.unpack('fff') for _ in range(vertices)]
    obj.Normals = [r.unpack('fff') for _ in range(vertices)]
    obj.UVs = [[r.unpack('ff') for _ in range(r.count(8))] for _ in range(vertices)]
    obj.Colors = [tuple(v/255 for v in r.unpack('BBBB')) for _ in range(vertices)]
    obj.Surfaces = [surface(r) for _ in range(surfaces)]
    # This exporter truncates the world's header face count to 16 bits on some
    # maps (Dockside: 90733 becomes 25197). Surface records are authoritative.
    obj.DeclaredFaceCount = face_count
    obj.LODs = [mesh_data(r, name, is_model, True) for _ in range(lod_count)]
    return obj


def instance(r, dynamic=False):
    name = r.string()
    destroyed, health = (r.string(), r.one('f')) if dynamic else ('', 0.)
    position, degrees, scale = r.unpack('fff'), r.unpack('fff'), r.unpack('fff')
    angles = tuple(math.radians(v) for v in degrees)
    return Record(Name=name, Position=position, Rotation=degrees, Rotation_euler=angles,
                  Rotation_mode=1, Scale=scale, DestroyedName=destroyed, Health=health,
                  Type=r.one('B') if dynamic else 0,
                  InstanceKind='DYNAMIC' if dynamic else 'STATIC')


def material(r, game):
    name, techset, surf_type = r.string(), r.string(), r.string()
    blending, sort_key, image_count, setting_count = r.unpack('BBBB')
    textures = [Record(Name=r.string(), TexType=r.string()) for _ in range(image_count)]
    raw, settings = [], {}
    for _ in range(setting_count):
        key, key_hash, data_type = r.string(), r.one('I'), r.one('B')
        values = r.unpack('ffff')
        raw.append(dict(settingName=key, settingHash=key_hash,
                        settingDataType=data_type, settingValue=values))
        settings[key] = ' '.join(format(v, '.9g') for v in values)
    for texture in textures:
        texture.SourceTexType = texture.TexType
        # BO2 compact technique prefixes agree with the v1 export semantics.
        # Alpha is opacity for blend/test/canopy, gloss only for opaque x0.
        if game == 5 and texture.TexType == 'colorMap':
            cutout = re.search(r'(?:^|_)[bt]0c0', techset) or 'treecanopy' in techset or techset == 'unlit_blend'
            if cutout:
                texture.TexType = 'colorOpacity'
            elif re.search(r'(?:^|_)r0c0.*x0', techset):
                texture.TexType = 'colorGloss'
        if game == 5:
            texture.TexType = {'Normal_Map':'normalMap', 'Color_Map':'colorMap',
                               'SpecularAndGloss':'specularMap'}.get(texture.TexType,texture.TexType)
    return Record(Name=name, TechSet=techset, SurfType=surf_type, Blending=blending,
                  SortKey=sort_key, Textures=textures, Settings=settings, RawSettings=raw)


def entities(text):
    result = []
    for block in re.findall(r'\{([^}]*)\}', text, re.S):
        props = dict(re.findall(r'"([^"\n]+)"\s*"([^"\n]*)"', block))
        name = props.get('model', '')
        if not name or name.startswith('*'):
            continue
        try:
            position = tuple(float(v) for v in props.get('origin', '0 0 0').split())
            degrees = tuple(float(v) for v in props.get('angles', '0 %s 0' % props.get('angle', '0')).split())
            scale = float(props.get('modelscale', '1'))
            if len(position) != 3 or len(degrees) != 3:
                continue
        except ValueError:
            continue
        result.append(Record(Name=name, Position=position, Rotation=degrees,
                             Rotation_euler=tuple(math.radians(v) for v in degrees),
                             Rotation_mode=1, Scale=(scale,)*3, InstanceKind='ENTITY',
                             ClassName=props.get('classname',''), Properties=props))
    return result


def read_map(stream, target):
    stream.seek(0)
    stream = io.BytesIO(stream.read())
    r = Reader(stream)
    if r.read(4) != b'C2M\x02':
        raise ValueError('Expected C2M version 2')
    game = r.one('B')
    if game >= len(GAMES):
        raise ValueError('Unsupported C2M v2 game identifier: %d' % game)
    target.Version, target.FileVersion = GAMES[game], 2
    target.Name, target.Skybox = r.string(), r.string()
    object_count, object_offset = r.one('I'), r.one('Q')
    static_count, dynamic_count, instance_offset = r.one('I'), r.one('I'), r.one('Q')
    image_count, image_offset = r.one('I'), r.one('Q')
    material_count, material_offset = r.one('I'), r.one('Q')
    light_count, light_offset, entity_offset = r.one('I'), r.one('Q'), r.one('Q')
    offsets = [object_offset, instance_offset, image_offset, material_offset, light_offset, entity_offset]
    if any(offset < stream.tell() or offset > r.end for offset in offsets):
        raise ValueError('Invalid C2M v2 section offsets')
    target.SectionOffsets = offsets
    def section_end(offset):
        return min((value for value in offsets if value > offset), default=r.end)
    r.section(object_offset, section_end(object_offset))
    target.Objects = [mesh_data(r, r.string(), index > 0) for index in range(object_count)]
    r.finish('geometry')
    r.section(instance_offset, section_end(instance_offset))
    target.StaticInstances = [instance(r) for _ in range(static_count)]
    target.DynamicInstances = [instance(r, True) for _ in range(dynamic_count)]
    r.finish('instances')
    # Images are exported separately; keep the binary table available verbatim.
    r.section(image_offset, section_end(image_offset))
    target.ImageCount = image_count
    target.ImageTable = r.read(r.limit-image_offset)
    r.section(material_offset, section_end(material_offset))
    material_list = [material(r, game) for _ in range(material_count)]
    target.Materials = {m.Name:m for m in material_list}
    r.finish('materials')
    for obj in target.Objects:
        for lod in [obj] + obj.LODs:
            for surf in lod.Surfaces:
                if any(index >= len(material_list) for index in surf.Materials):
                    raise ValueError('C2M v2 invalid material index: ' + surf.Name)
                surf.Materials = [material_list[index].Name for index in surf.Materials]
    r.section(light_offset, section_end(light_offset))
    target.Lights = []
    for _ in range(light_count):
        light_type = r.one('B')
        if light_type not in range(4):
            raise ValueError('Unknown C2M v2 light type')
        target.Lights.append(Record(Type=('SUN','SPOT','POINT','AREA')[light_type],
            Origin=r.unpack('fff'), Direction=r.unpack('fff'), Angles=r.unpack('fff'),
            Color=r.unpack('ffff'), Radius=r.one('f'), CosHalfFovOuter=r.one('f'),
            CosHalfFovInner=r.one('f'), dAttenuation=r.one('f')))
    r.finish('lights')
    r.section(entity_offset, r.end)
    target.EntityText = r.read(r.end-entity_offset).decode('utf-8', errors='replace')
    target.EntityInstances = entities(target.EntityText)
    # Entity placements stay separate until verified against static/dynamic data.
    target.ModelInstances = target.StaticInstances + target.DynamicInstances
    return target
