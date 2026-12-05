import os
import math
from .BinaryReader import*

CoDVersions = {
	0 : "modern_warfare",
	1 : "world_at_war",
	2 : "modern_warfare_2",
	3 : "black_ops",
	4 : "modern_warfare_3",
	5 : "black_ops_2",
	6 : "ghosts",
	7 : "advanced_warfare",
	8 : "black_ops_3",
	9 : "modern_warfare_rm",
	10: "infinite_warfare",
	11 : "world_war_2",
    12 : "black_ops_4",
    13 : "modern_warfare_4",
    14 : "modern_warfare_2_rm",
    15 : "black_ops_5"
}
CoDLights = {
    1 : "SUN",
    2 : "SPOT",
    3 : "SPOT",
    4 : "SPOT",
    5 : "POINT",
}
CoDMaterialSettings = {
    0 : "colorTint",
    1 : "detailScale",
    2 : "detailScale1",
    3 : "detailScale2",
    4 : "detailScale3",
    5 : "specColorTint",
    6 : "rowCount",
    7 : "columnCount",
    8 : "imageTime",
}
class CoDMap(object):
    Name = ""
    Skybox = ""
    AmbientColor = []
    Version = ""
    Objects = []
    ModelInstances = []
    Lights = []
    Materials = {}
    def __init__(self, file):
        start = file.tell()
        header = file.read(4)
        file.seek(start)
        if header == b'C2M\x02':
            from .C2MReaderV2 import read_map
            read_map(file, self)
            return
        if header != b'C2M\x01':
            raise ValueError('Unsupported or invalid C2M format header: %r' % header)
        self.FileVersion = 1
        self.Objects = []
        self.ModelInstances = []
        self.Lights = []
        self.Materials = {}
        # Read header
        magic = read_bytes(file, 3)
        file_version = read_byte(file)
        game_version = read_byte(file)
        # Check magic before accepting any records.
        if magic != [67,50,77]:
            raise ValueError('Invalid C2M magic')
        if game_version not in CoDVersions:
            raise ValueError('Unsupported C2M game identifier: %d' % game_version)
        self.Version = CoDVersions[game_version]
        print(self.Version)

        # Read map name
        self.Name = read_string(file)
        # Read skybox name
        self.Skybox = read_string(file)
        # Read objects
        objectCount = read_uint(file)
        for x in range(objectCount):
            self.Objects.append(CoDMesh(file))
        materialCount = read_uint(file)
        for x in range(materialCount):
            material = CoDMaterial(file)
            self.Materials[material.Name] = material
        # Read model instances
        instanceCount = read_uint(file)
        for x in range(instanceCount):
            self.ModelInstances.append(CoDModelInstance(file))
        # Read lights
        lightCount = read_uint(file)
        for x in range(lightCount):
            light = CoDLight(file)
            self.Lights.append(light)
class CoDSurface(object):
    Name = ""
    Faces = []
    Materials = []
    UVCount = 0
    VCCount = 0
    def __init__(self, file):
        self.Name = read_string(file)
        self.Faces = []
        self.Materials = []

        materialCount = read_uint(file)
        for x in range(materialCount):
            self.Materials.append(read_string(file))
        face_count = read_uint(file)
        for f in range(face_count):
            faceVerts = []
            # Read indices of triangle -- [0] position/normal/uv, [1] layerUV
            for x in range(3):
                vertex_index = read_uint(file)
                faceVerts.append(vertex_index)
            # Add face to surface
            self.Faces.append(faceVerts)
class CoDMesh(object):
    Name = ""
    Vertices = []
    Normals = []
    UVs = []
    Colors = []
    Surfaces = []
    IS_XMODEL = False
    def __init__(self, file):
        self.Name = read_string(file)
        self.Vertices = []
        self.Normals = []
        self.UVs = []
        self.Colors = []
        self.Surfaces = []
        self.IS_XMODEL = read_bool(file)

        # Read vertices
        vertex_count = read_uint(file)
        for i in range(vertex_count):
            # Read vertex & add it
            self.Vertices.append([read_float(file),
                                  read_float(file),
                                  read_float(file)])
        # Read normals
        normal_count = read_uint(file)
        for i in range(normal_count):
            # Read normal & add it
            self.Normals.append([read_float(file),
                                 read_float(file),
                                 read_float(file)])
        # Read UVs
        uv_count = read_uint(file)
        for i in range(uv_count):
            # Read UV & add it
            uvSet_count = read_uint(file)
            uvSet = []
            for u in range(uvSet_count):
                uvSet.append([read_float(file),
                              read_float(file)])
            
            self.UVs.append(uvSet)
        # Read Colors
        color_count = read_uint(file)
        for i in range(color_count):
            # Read normal & add it
            self.Colors.append([(read_byte(file))/255,
                                (read_byte(file))/255,
                                (read_byte(file))/255,
                                (read_byte(file))/255])
        # Read Surfaces
        surf_count = read_uint(file)
        for i in range(surf_count):
            # Add surface
            self.Surfaces.append(CoDSurface(file))
class CoDModelInstance(object):
    Name = ""
    Position = ()
    Rotation = ()
    Rotation_euler = ()
    Rotation_mode = 0
    Scale = ()
    def __init__(self, file):
        # Read name
        self.Name = read_string(file)
        # Read position
        self.Position = (read_float(file), read_float(file), read_float(file))
        # Read rotation
        self.Rotation_mode = read_byte(file)
        # Quaternion
        if self.Rotation_mode == 0:
            QuatRotation = [read_float(file), read_float(file), read_float(file), read_float(file)]
            self.Rotation = (QuatRotation[3], QuatRotation[0], QuatRotation[1], QuatRotation[2]) # Convert XYZW to WXYZ
        # Degrees
        elif self.Rotation_mode == 1:
            self.Rotation = (read_float(file), read_float(file), read_float(file))
            # Make euler variation
            self.Rotation_euler = (math.radians(self.Rotation[0]),
                                   math.radians(self.Rotation[1]),
                                   math.radians(self.Rotation[2]))
        # Read scale & apply
        self.Scale = (read_float(file), read_float(file), read_float(file))

class CoDMaterial(object):
    Name = ""
    TechSet = ""
    SortKey = 0
    Textures = []
    Settings = {}
    def __init__(self, file):
        # Read material name
        self.Name = read_string(file)
        self.TechSet = read_string(file)
        self.SortKey = read_byte(file)
        self.Textures = []
        self.Settings = {}
        # Read image count
        imageCount = read_byte(file)
        # Read images
        for i in range(imageCount):
            self.Textures.append(CoDTexture(file))
        # Read settings
        settingsCount = read_byte(file)
        for i in range(settingsCount):
            setting = CoDMaterialSettings[read_byte(file)]
            value = read_string(file)
            self.Settings[setting] = value
class CoDTexture(object):
    Name = ""
    TexType = ""
    def __init__(self, file):
        # Read texture name
        self.Name = read_string(file)
        # Read texture type
        self.TexType = read_string(file)

class CoDLight(object):
    Type = ""
    Origin = []
    Direction = []
    Color = []
    Angles = []
    Radius = 0.0
    CosHalfFovOuter = 0.0
    CosHalfFovInner = 0.0
    dAttenuation = 0.0
    def __init__(self, file):
        self.Type = CoDLights[read_byte(file)]
        self.Origin = (read_float(file), read_float(file), read_float(file))
        self.Direction = [read_float(file), read_float(file), read_float(file)]
        self.Angles = (read_float(file), read_float(file), read_float(file))
        self.Color = [read_float(file), read_float(file), read_float(file), read_float(file)]
        self.Radius = read_float(file)
        self.CosHalfFovOuter = read_float(file)
        self.CosHalfFovInner = read_float(file)
        self.dAttenuation = read_float(file)
