"""SEModel scene import. File units stay intact; the selected unit affects the rig root once."""
import json
import math
import os
import time
from collections import Counter, defaultdict

import bpy
import bmesh
from mathutils import Matrix, Quaternion, Vector
from . import semodel as SEModel
from . import material_builder

UNIT_SCALES = {'RAW': 1.0, 'INCH': 0.0254, 'CM': 0.01, 'M': 1.0}
DEFAULTS = dict(material_type='OCTANE', normal_y='DIRECTX', set_octane_engine=True,
                texture_folder='', source_units='RAW', bo2_camo='NONE', diffuse_alpha='AUTO',
                specular_alpha='AUTO', material_profile='AUTO', glass_ior=1.5,
                water_ior=1.333, glass_roughness=0.03, water_roughness=0.02,
                absorption_density=0.0, absorption_color=(0.1, 0.1, 0.1))


class ImportReport:
    def __init__(self):
        self.files = []
        self.issues = []
        self.meshes = []
        self.timings = Counter()
        self.counts = Counter()
        self.current_file = ''
        self.text_name = ''

    def issue(self, kind, **details):
        self.issues.append(dict(kind=kind, file=self.current_file, **details))

    def write(self):
        failed = any(i['kind'] in ('import_failed', 'failed_material', 'invalid_face', 'invalid_weight') for i in self.issues)
        partial = any(i['kind'] in ('missing_texture', 'unsupported_layers', 'unsupported_material', 'unsupported_bind_scale') for i in self.issues)
        data = dict(status='FAILED' if failed else 'PARTIAL' if partial else 'IMPORTED_WITH_NOTES' if self.issues else 'IMPORTED',
                    files=self.files, counts=dict(self.counts), seconds=dict(self.timings),
                    issues=self.issues, meshes=self.meshes,
                    limits=['Source alpha and optical properties are not defined by the simple material format.',
                            'Import completion is not a rendered appearance or animation playback check.'])
        text = bpy.data.texts.new('SEModel Import Report.json')
        text.write(json.dumps(data, indent=2))
        self.text_name = text.name
        return data


def _closed(mesh):
    edges = Counter()
    for face in mesh.faces:
        a, b, c = face.indices
        edges.update((tuple(sorted((a, b))), tuple(sorted((b, c))), tuple(sorted((c, a)))))
    return bool(edges) and all(count == 2 for count in edges.values())


def _bone_matrices(model, report):
    count = len(model.bones)
    if len({b.name for b in model.bones}) != count:
        raise ValueError('Duplicate source bone names cannot be represented safely')
    flags = model.header.bonePresenceFlags
    local, global_ = bool(flags & 2), bool(flags & 1)
    if count and not (local or global_):
        raise ValueError('Skeleton contains neither local nor global source transforms')
    matrices, visiting = {}, set()
    def matrix(index):
        if index in matrices:
            return matrices[index]
        if index in visiting:
            raise ValueError('Cyclic source bone hierarchy')
        visiting.add(index)
        bone = model.bones[index]
        if bone.boneParent >= count or bone.boneParent < -1:
            raise ValueError('Invalid parent index for bone ' + bone.name)
        position = bone.localPosition if local else bone.globalPosition
        rotation = bone.localRotation if local else bone.globalRotation
        scale = tuple(bone.scale) if flags & 4 else (1.0, 1.0, 1.0)
        if any(not math.isfinite(v) for v in (*position, *rotation, *scale)):
            raise ValueError('Nonfinite bone transform: ' + bone.name)
        q = Quaternion((rotation[3], rotation[0], rotation[1], rotation[2]))
        if q.magnitude == 0:
            raise ValueError('Zero bone quaternion: ' + bone.name)
        q.normalize()
        result = Matrix.Translation(Vector(position)) @ q.to_matrix().to_4x4() @ Matrix.Diagonal((*scale, 1.0))
        if local and bone.boneParent >= 0:
            result = matrix(bone.boneParent) @ result
        if any(abs(v - 1.0) > 1e-6 for v in scale):
            report.issue('unsupported_bind_scale', bone=bone.name, source_scale=scale,
                         cause='Scale composed into hierarchy positions; arbitrary nonuniform rest/bind scaling needs animation validation')
        matrices[index] = result
        visiting.remove(index)
        return result
    for i in range(count):
        matrix(i)
    return matrices


def _bone_visual():
    for ob in bpy.data.objects:
        if ob.get('semodel_shared_bone_visual'):
            return ob
    mesh = bpy.data.meshes.new('SEModel Bone Display')
    bm = bmesh.new()
    bmesh.ops.create_icosphere(bm, subdivisions=1, radius=1)
    bm.to_mesh(mesh)
    bm.free()
    ob = bpy.data.objects.new('SEModel Bone Display', mesh)
    ob.use_fake_user = True
    ob['semodel_shared_bone_visual'] = True
    return ob


def _load_one(context, filepath, options, report):
    from .bo2_camo import validate_option, override_material
    validate_option(options.get('bo2_camo', 'NONE'), options['material_type'])
    report.current_file = os.path.abspath(filepath)
    start = time.perf_counter()
    if not os.path.isfile(filepath):
        raise FileNotFoundError(filepath)
    model = SEModel.Model(filepath)
    report.timings['parse'] += time.perf_counter() - start
    if not model.meshes and not model.bones:
        raise ValueError('No source meshes or skeleton found')
    matrices = _bone_matrices(model, report)
    target = context.view_layer.active_layer_collection.collection
    collection = bpy.data.collections.new(os.path.splitext(os.path.basename(filepath))[0])
    target.children.link(collection)
    collection['semodel_source'] = report.current_file
    resolver = material_builder.TextureResolver(filepath, options['texture_folder'], report)
    built_materials = {}
    def material(index, uv_name, closed):
        if index < 0:
            return None
        if index >= len(model.materials):
            report.issue('failed_material', source_index=index, cause='Material reference out of range')
            return None
        cache_key = (index, uv_name, closed)
        if cache_key not in built_materials:
            source = model.materials[index]
            if not source.isSimpleMaterial:
                report.issue('unsupported_material', material=source.name, cause='Custom material payload is not decoded by this format reader')
            tick = time.perf_counter()
            try:
                built_materials[cache_key] = material_builder.build_material(source, resolver, options, report, closed, uv_name)
            except Exception as exc:
                report.issue('failed_material', material=source.name, cause=repr(exc))
                built_materials[cache_key] = None
            if built_materials[cache_key] is not None and options.get('bo2_camo', 'NONE') != 'NONE':
                built_materials[cache_key] = override_material(
                    context, built_materials[cache_key], source, resolver, options, report)
            report.timings['materials_and_textures'] += time.perf_counter() - tick
        return built_materials[cache_key]
    objects = []
    for mesh_index, source in enumerate(model.meshes):
        tick = time.perf_counter()
        mesh = bpy.data.meshes.new('SEModelMesh')
        bm = bmesh.new()
        colors = bm.loops.layers.color.new('Color')
        source_index_layer = bm.verts.layers.int.new('semodel_source_vertex')
        weight_assignments = defaultdict(list)
        uvs = [bm.loops.layers.uv.new('UVSet_%d' % i) for i in range(source.matReferenceCount)]
        for index, vertex in enumerate(source.vertices):
            if any(not math.isfinite(c) for c in vertex.position):
                raise ValueError('Nonfinite mesh position in mesh %d vertex %d' % (mesh_index, index))
            imported_vertex = bm.verts.new(Vector(vertex.position))
            imported_vertex[source_index_layer] = index
        bm.verts.ensure_lookup_table()
        source_bm_vertices = list(bm.verts)
        # BMesh cannot represent opposite faces sharing the same three vertices.
        # Keep the source vertex table indexed, and split only the repeated face
        # corners. The point attribute retains their source identity for weights.
        vertex_source_indices = list(range(len(source.vertices)))
        def collect_weights(index, source_index):
            vertex = source.vertices[source_index]
            for bone_index, weight in vertex.weights:
                if weight <= 0:
                    continue
                if bone_index < 0 or bone_index >= len(model.bones) or not math.isfinite(weight):
                    report.issue('invalid_weight', mesh=mesh_index, vertex=index, bone=int(bone_index), weight=float(weight))
                    continue
                weight_assignments[(int(bone_index), float(weight))].append(index)
        normals = []
        seen_faces = {}
        for face_index, face in enumerate(source.faces):
            indices = [face.indices[0], face.indices[2], face.indices[1]]
            if any(i < 0 or i >= len(source.vertices) for i in indices):
                report.issue('invalid_face', mesh=mesh_index, face=face_index, cause='Vertex index out of range')
                continue
            if len(set(indices)) != 3:
                report.issue('invalid_face', mesh=mesh_index, face=face_index, cause='Repeated vertex in triangle')
                continue
            face_key = tuple(sorted(indices))
            vertices = [source_bm_vertices[i] for i in indices]
            if face_key in seen_faces:
                first_index, first_order = seen_faces[face_key]
                same_winding = any(indices == first_order[i:] + first_order[:i] for i in range(3))
                vertices = []
                for source_index in indices:
                    copied = bm.verts.new(Vector(source.vertices[source_index].position))
                    copied[source_index_layer] = source_index
                    vertex_source_indices.append(source_index)
                    vertices.append(copied)
                report.issue('duplicate_face_preserved', mesh=mesh_index, face=face_index,
                             first_source_face=first_index, copied_corner_vertices=3,
                             winding='same' if same_winding else 'opposite',
                             cause='Coincident source triangle retained using separate corners; UVs, colors, normals and weights copied from the same source vertices')
            else:
                seen_faces[face_key] = (face_index, indices)
            try:
                face = bm.faces.new(vertices)
            except ValueError as exc:
                report.issue('invalid_face', mesh=mesh_index, face=face_index, cause=str(exc))
                continue
            for loop, index in zip(face.loops, indices):
                vertex = source.vertices[index]
                for uv_index, uv_layer in enumerate(uvs):
                    uv = vertex.uvLayers[uv_index]
                    loop[uv_layer].uv = (uv[0], 1.0 - uv[1])
                loop[colors] = vertex.color
                normals.append(vertex.normal)
            face.material_index = 0
        bm.to_mesh(mesh)
        bm.free()
        mesh.validate(clean_customdata=False)
        mesh.polygons.foreach_set('use_smooth', [True] * len(mesh.polygons))
        if model.header.meshPresenceFlags & 2 and len(normals) == len(mesh.loops):
            mesh.normals_split_custom_set(normals)
        elif model.header.meshPresenceFlags & 2:
            report.issue('custom_normals_skipped', mesh=mesh_index, cause='Loop count changed during mesh validation')
        obj = bpy.data.objects.new(collection.name + '_mesh_%d' % mesh_index, mesh)
        collection.objects.link(obj)
        objects.append(obj)
        refs = list(source.materialReferences)
        closed = _closed(source)
        obj['semodel_source_material_references'] = json.dumps(refs)
        obj['semodel_source_mesh_index'] = mesh_index
        if any(any(abs(channel - 1.0) > 1e-6 for channel in vertex.color) for vertex in source.vertices):
            report.issue('vertex_color_semantics', object=obj.name,
                         cause='Source RGBA values retained as Color corner attribute; the format does not identify whether they are tint, lighting or blend weights')
        if len(refs) > 1:
            report.issue('unsupported_layers', object=obj.name, source_material_references=refs,
                         cause='All UV sets and layer materials preserved; source blend semantics are absent. Only the first valid material is rendered.')
        for layer, index in enumerate(refs):
            if index < 0:
                continue
            assigned = material(index, 'UVSet_%d' % layer, closed)
            if assigned:
                mesh.materials.append(assigned)
            else:
                report.issue('object_without_material', object=obj.name, source_index=index)
        if not refs:
            report.issue('source_without_material', object=obj.name, cause='No material references stored by source')
        for bone in model.bones:
            obj.vertex_groups.new(name=bone.name)
        # Assign through object groups after mesh validation. Deform entries
        # created before the groups exist can be discarded during validation.
        # Exact equal source weights are batched to retain indexed import speed.
        source_vertex_attribute = mesh.attributes.get('semodel_source_vertex')
        if len(mesh.vertices) != len(vertex_source_indices) or source_vertex_attribute is None:
            report.issue('invalid_weight', mesh=mesh_index,
                         cause='Vertex count changed during validation; source weight indices cannot be applied safely')
        else:
            for vertex in mesh.vertices:
                source_index = source_vertex_attribute.data[vertex.index].value
                if source_index < 0 or source_index >= len(source.vertices):
                    report.issue('invalid_weight', mesh=mesh_index, vertex=vertex.index,
                                 cause='Source vertex mapping changed during mesh validation')
                    continue
                collect_weights(vertex.index, source_index)
            for (bone_index, weight), indices in weight_assignments.items():
                obj.vertex_groups[bone_index].add(indices, weight, 'REPLACE')
        report.meshes.append(dict(source_file=report.current_file, object=obj.name,
                                  source_vertices=len(source.vertices), imported_vertices=len(mesh.vertices),
                                  source_faces=len(source.faces), imported_faces=len(mesh.polygons),
                                  copied_face_corners=len(vertex_source_indices)-len(source.vertices),
                                  uv_sets=len(mesh.uv_layers), material_references=refs,
                                  assigned_materials=[m.name for m in mesh.materials]))
        report.counts['meshes'] += 1
        report.counts['vertices'] += len(mesh.vertices)
        report.counts['faces'] += len(mesh.polygons)
        report.timings['geometry_including_assignment'] += time.perf_counter() - tick
    tick = time.perf_counter()
    if model.bones:
        armature = bpy.data.armatures.new(collection.name + '_armature')
        armature.display_type = 'STICK'
        root = bpy.data.objects.new(collection.name + '_rig', armature)
        collection.objects.link(root)
        context.view_layer.objects.active = root
        if context.object and context.object.mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        root.select_set(True)
        bpy.ops.object.mode_set(mode='EDIT')
        for index, bone in enumerate(model.bones):
            edit = armature.edit_bones.new(bone.name)
            world = matrices[index]
            edit.head = world.translation
            edit.tail = edit.head + (world.to_quaternion() @ Vector((0, 0.05, 0)))
            rigid = world.to_quaternion().to_matrix().to_4x4()
            rigid.translation = world.translation
            edit.matrix = rigid
        for index, bone in enumerate(model.bones):
            if bone.boneParent >= 0:
                armature.edit_bones[index].parent = armature.edit_bones[bone.boneParent]
        bpy.ops.object.mode_set(mode='OBJECT')
        display = _bone_visual()
        for bone in root.pose.bones:
            bone.custom_shape = display
        for obj in objects:
            modifier = obj.modifiers.new('Armature Rig', 'ARMATURE')
            modifier.object = root
            modifier.use_bone_envelopes = False
            modifier.use_vertex_groups = True
            obj.parent = root
            # Skinning changes evaluated vertex positions, including weapons
            # whose individual parts are animated by bones.
            if hasattr(obj, 'octane'):
                obj.octane.object_mesh_type = 'Reshapable proxy'
            else:
                obj['octane'] = {'object_mesh_type': 'Reshapable proxy'}
    else:
        root = bpy.data.objects.new(collection.name + '_root', None)
        collection.objects.link(root)
        for obj in objects:
            obj.parent = root
            if hasattr(obj, 'octane'):
                obj.octane.object_mesh_type = 'Auto'
            else:
                obj['octane'] = {'object_mesh_type': 'Auto'}
    scale = UNIT_SCALES[options['source_units']]
    root.scale = (scale,) * 3
    root['semodel_source_units'] = options['source_units']
    root['semodel_unit_scale'] = scale
    root['semodel_source_path'] = report.current_file
    root['semodel_source_bone_scales'] = json.dumps({b.name: list(b.scale) for b in model.bones})
    root['semodel_source_material_names'] = json.dumps([m.name for m in model.materials])
    # Resolve unused source materials too, so missing exports are still diagnosed.
    used = {key[0] for key in built_materials}
    for index in range(len(model.materials)):
        if index not in used:
            material(index, 'UVSet_0', False)
    report.counts['bones'] += len(model.bones)
    report.timings['skeleton'] += time.perf_counter() - tick
    context.view_layer.objects.active = root
    for obj in context.selected_objects:
        obj.select_set(False)
    root.select_set(True)
    report.files.append(dict(path=report.current_file, collection=collection.name, root=root.name,
                             source_units=options['source_units'], root_scale=scale))
    report.timings['total'] += time.perf_counter() - start
    return root


def _snapshot_data():
    # References, rather than names, distinguish a newly created .001 datablock
    # from any existing user data with the same displayed base name.
    return {name: set(getattr(bpy.data, name)) for name in
            ('objects', 'collections', 'meshes', 'armatures', 'materials', 'node_groups', 'images')}


def _rollback_new_data(context, snapshot, report):
    removed, retained = Counter(), []
    if context.object and context.object.mode != 'OBJECT':
        try:
            bpy.ops.object.mode_set(mode='OBJECT')
        except Exception as exc:
            report.issue('rollback_mode_failed', cause=repr(exc))
    # Remove object users first. Never remove a pre-existing ID or alter a
    # pre-existing material, even when it was reused by the failed file.
    for name in ('objects', 'collections', 'meshes', 'armatures', 'materials', 'node_groups', 'images'):
        data = getattr(bpy.data, name)
        for item in list(data):
            if item in snapshot[name]:
                continue
            item_name = item.name
            try:
                if name in ('objects', 'collections'):
                    data.remove(item, do_unlink=True)
                elif item.users == 0 or (item.use_fake_user and item.users == 1):
                    data.remove(item)
                else:
                    retained.append(dict(type=name, name=item_name, users=item.users))
                    continue
                removed[name] += 1
            except Exception as exc:
                retained.append(dict(type=name, name=item_name, error=repr(exc)))
    report.issue('failed_file_rollback', removed=dict(removed), retained_new_data=retained,
                 cause='Only data created during this failed file import was eligible for removal; existing data was preserved')


def load(self, context, filepath='', report=None, **settings):
    options = dict(DEFAULTS)
    options.update({k: v for k, v in settings.items() if k in DEFAULTS})
    own_report = report is None
    report = report or ImportReport()
    snapshot = _snapshot_data()
    prior_active = context.view_layer.objects.active
    prior_selected = list(context.selected_objects)
    prior_mode = prior_active.mode if prior_active else 'OBJECT'
    prior_counts = report.counts.copy()
    prior_mesh_reports = len(report.meshes)
    try:
        if options['material_type'] == 'OCTANE' and not material_builder.octane_available():
            raise RuntimeError('Enable the Octane add-on or choose Blender Principled materials')
        if context.object and context.object.mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        _load_one(context, filepath, options, report)
        success = True
    except Exception as exc:
        report.issue('import_failed', path=filepath, cause=repr(exc))
        _rollback_new_data(context, snapshot, report)
        report.counts = prior_counts
        for mesh_report in report.meshes[prior_mesh_reports:]:
            mesh_report['rolled_back'] = True
        try:
            for obj in context.selected_objects:
                obj.select_set(False)
            for obj in prior_selected:
                obj.select_set(True)
            context.view_layer.objects.active = prior_active
            if prior_active and prior_mode != 'OBJECT':
                bpy.ops.object.mode_set(mode=prior_mode)
        except Exception as restore_error:
            report.issue('context_restore_failed', cause=repr(restore_error))
        success = False
    if own_report:
        data = report.write()
        if self is not None:
            self.report({'INFO' if data['status'] == 'IMPORTED' else 'WARNING'}, 'SEModel: %s. See %s in Text Editor.' % (data['status'], report.text_name))
    return success
