"""Conservative BO2 material rules shared by both renderer backends.

Compact technique names carry channel meaning. Object names alone cannot
establish PBR metalness, thickness, or a measured physical material.
"""
import re


def is_single_layer_screen(material):
    """Recognize the exported BO2 unlit one-layer shader, not object names."""
    return material.TechSet.casefold() in ('sw4_3d_unlit_1layer','sw4_3d_unlit_1layer_nofog')


def is_layered_screen(material):
    return material.TechSet.casefold() == 'sw4_3d_unlit_3layer_bobble'


def texture_role(material, texture):
    if is_single_layer_screen(material) and texture.TexType == 'Layer1Map':
        return 'colorMap'
    return texture.TexType


def is_unlit(material):
    return material.TechSet.casefold() in ('unlit_replace','unlit_add','unlit_blend') or is_single_layer_screen(material)


def emission_profile(material):
    """Art-directed starting radiance, not a watts/lumens conversion.

    Apply only after an unlit shader has been identified. Unlit backdrops and
    decals must not become giant area lights. Names refine that shader evidence;
    they do not establish measured physical output.
    """
    name = getattr(material, 'SourceName', material.Name).casefold()
    if any(t in name for t in ('vista', 'sky', 'decal', 'fillet', 'black_true', 'color_black')):
        return ('backdrop/decal', 0.15, False)
    if is_single_layer_screen(material) or any(t in name for t in ('screen', 'scanner', 'biometric', 'panel', 'monitor', 'display')):
        return ('screen/indicator', 0.4, True)
    if any(t in name for t in ('sign', 'ads_', 'neon', 'led', 'glow')):
        return ('sign/LED', 0.8, True)
    if any(t in name for t in ('stadium', 'yard_light', 'flood')):
        return ('flood fixture', 4.0, True)
    if any(t in name for t in ('lamp', 'light', 'bulb')):
        return ('lamp fixture', 2.0, True)
    return ('unclassified unlit', 0.25, False)


def emission_strength(material):
    key = 'hdrAmount' if is_single_layer_screen(material) or is_layered_screen(material) else 'scaleRGB'
    value = source_vector(material, key, 1)
    raw = max(0.0, value[0]) if value else 1.0
    # Preserve source-off state and modest relative variation; game HDR values
    # are shader/display multipliers, not Octane emitter power.
    relative = min(2.0, raw ** 0.5) if raw else 0.0
    return emission_profile(material)[1] * relative


def is_multiply(material):
    technique = material.TechSet.casefold()
    return technique == 'multiply' or bool(re.search(r'(?:^|_)m0c0', technique))


def is_glass(material):
    technique = material.TechSet.casefold()
    name = getattr(material, 'SourceName', material.Name).casefold()
    if hasattr(material, 'Blending') and not re.search(r'(?:^|_)b0c0', technique) and 'glass' not in technique:
        return False
    return 'glass' in name + ' ' + technique and not any(
        token in name for token in ('broken', 'shatter', 'decal_glass', 'fiberglass'))


def source_vector(material, key, size=3):
    try:
        values = tuple(float(v) for v in material.Settings[key].split())
        if len(values) < size:
            return None
        return values[:size]
    except (KeyError, ValueError, TypeError, AttributeError):
        return None
