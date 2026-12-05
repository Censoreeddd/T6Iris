"""Build the external OBJ reader against Iris's pinned dependencies and test model loading."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='T6 Iris source including the external mesh implementation')
    parser.add_argument('--dependencies', type=Path, help="Checkout with the project's populated core/third-party")
    parser.add_argument('--slate', type=Path, help='Optional Iris_Slate.obj to verify the sample prop')
    args = parser.parse_args()
    src = args.source.resolve() / 'core/src'
    vendor = (args.dependencies or args.source).resolve() / 'core/third-party'
    inputs = [str(src / 'Components/ExternalMesh.cpp'), str(vendor / 'tinyobjloader/tiny_obj_loader.cc'),
              str(Path(__file__).resolve().with_name('external_mesh_test.cpp'))]
    with tempfile.TemporaryDirectory() as temp:
        base = Path(temp)
        program = base / ('read-obj.exe' if os.name == 'nt' else 'read-obj')
        if os.name == 'nt':
            command = ['cl', '/nologo', '/std:c++20', '/EHsc', '/utf-8', '/DIRIS_EXTERNAL_MESH_STANDALONE',
                       '/I' + str(src), '/I' + str(vendor / 'glm'), '/I' + str(vendor / 'tinyobjloader'),
                       *inputs, '/Fe:' + str(program)]
        else:
            command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-fsanitize=undefined',
                       '-I', str(src), '-isystem', str(vendor / 'glm'), '-isystem', str(vendor / 'tinyobjloader'),
                       *inputs, '-o', str(program)]
        subprocess.run(command, cwd=temp, check=True)
        folder = base / 'Models and Materials'
        folder.mkdir()
        # One weighted triangle with a root and a child. All fields use SEModel v1 byte order.
        data = bytearray(struct.pack('<7sHH3B3I3x', b'SEModel', 1, 20, 7, 2, 9, 2, 1, 1))
        data.extend(b'root\0hand\0')
        for parent, z in [(-1, 0), (0, 2.54)]:
            data.extend(struct.pack('<Bi7f', 0, parent, 0, 0, z, 0, 0, 0, 1))
        data.extend(struct.pack('<3BII', 0, 1, 1, 3, 1))
        data.extend(struct.pack('<9f6f', 0,0,0, 2.54,0,0, 0,2.54,0, 0,0, 1,0, 0,1))
        for bone in (0,1,1):
            data.extend(struct.pack('<Bf', bone, 1))
        data.extend(struct.pack('<3Bi', 0,1,2, 0))
        data.extend(b'Leaves\0\1leaf.png\0\0\0')
        (folder / 'tree.SEMODEL').write_bytes(data)
        (folder / 'bad.semodel').write_bytes(data[:-2])
        command = [str(program), str(folder)]
        if args.slate:
            command.append(str(args.slate.resolve()))
        subprocess.run(command, cwd=temp, check=True)


if __name__ == '__main__':
    main()
