"""Versioned integration API; callers own their surrounding transaction."""
from dataclasses import dataclass
from . import import_semodel
from .bo2_camo import validate_option

API_VERSION = (1, 2)

@dataclass
class ImportResult:
    root: object
    meshes: tuple
    armature: object
    collection: object
    diagnostics: object

def import_model(context, filepath, **settings):
    options = dict(import_semodel.DEFAULTS)
    unknown = set(settings) - set(options)
    if unknown:
        raise ValueError('Unknown SEModel options: ' + ', '.join(sorted(unknown)))
    options.update(settings)
    validate_option(options.get('bo2_camo', 'NONE'), options['material_type'])
    if options['source_units'] not in import_semodel.UNIT_SCALES:
        raise ValueError('Unknown model units')
    if options['material_type'] == 'OCTANE' and not import_semodel.material_builder.octane_available():
        raise RuntimeError('Octane is unavailable')
    report = import_semodel.ImportReport()
    snapshot = import_semodel._snapshot_data()
    try:
        root = import_semodel._load_one(context, filepath, options, report)
        return ImportResult(root, tuple(o for o in root.children if o.type == 'MESH'),
                            root if root.type == 'ARMATURE' else None,
                            root.users_collection[0], report)
    except BaseException:
        import_semodel._rollback_new_data(context, snapshot, report)
        raise
