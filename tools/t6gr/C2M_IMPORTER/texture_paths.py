"""Locate textures beside either generation of C2M export folders."""
from pathlib import Path

EXTENSIONS = {'.tga', '.png', '.dds', '.tif', '.tiff', '.exr'}

def find_texture_directory(file_path, game):
    path = Path(file_path)
    candidates = []
    for parent in path.parents:
        if parent.name.casefold() == 'exported_maps':
            candidates.append(parent.parent / 'exported_images' / game)
            break
    candidates += [path.parent/'images', path.parent/'exported_images'/game, path.parent]
    return str(next((p for p in candidates if p.is_dir() and
        any(f.is_file() and f.suffix.casefold() in EXTENSIONS for f in p.iterdir())), candidates[0]))
