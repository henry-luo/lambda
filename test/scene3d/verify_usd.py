"""Reopen the static Scene3D fixtures and Lambda exports with independent USD tools."""
from pathlib import Path
import struct
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "test/scene3d/assets/usd"

# Exercise both structured output and the explicit dependency-packaging route.
EXPORT = """
import stage: lambda.scene.stage
import usd: lambda.scene.usd

pn main() {
    let root="test/scene3d/assets/usd/"
    let room=usd.read_stage(root++"shot.usda")^
    let tile=usd.read_stage(root++"tile.usda")^
    let revised=stage.change_fields(tile,tile.document.root,"/Tile",{visible:false})^
    output(usd.encode(room,'usdz')^,"DEST/shot.usdz")^
    output(stage.flatten(room)^,"DEST/flat.usda")^
    output(usd.encode(revised)^,"DEST/revised.usda")^
    output(<mesh name:"Panel",positions:[[0,0,0],[1,0,0],[0,1,0]],
        faces:[[0,1,2]],uvs:[[0,0],[1,0],[0,1]]>,"DEST/panel.usdz")^
}
"""


def run(*args):
    result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    if result.returncode or (args[0] == "usdchecker" and "Failed!" in result.stdout):
        raise RuntimeError(f"{args} failed\n{result.stdout}\n{result.stderr}")
    if result.stderr:
        print(result.stderr, end="")
    return result.stdout


def check_archive(path, expected):
    data = path.read_bytes()
    with zipfile.ZipFile(path) as package:
        assert package.testzip() is None
        entries = sorted(package.infolist(), key=lambda entry: entry.header_offset)
        assert [entry.filename for entry in entries] == expected
        for entry in entries:
            assert entry.compress_type == zipfile.ZIP_STORED
            sizes = struct.unpack_from("<HH", data, entry.header_offset + 26)
            assert (entry.header_offset + 30 + sum(sizes)) % 64 == 0
            if path.stem == "shot":
                assert package.read(entry) == (ASSETS / entry.filename).read_bytes()


def verify(folder):
    script = folder / "write.ls"
    script.write_text(EXPORT.replace("DEST", folder.relative_to(ROOT).as_posix()))
    run("./lambda.exe", "run", script)
    check_archive(folder / "shot.usdz", ["shot.usda", "scene.usda"])
    check_archive(folder / "panel.usdz", ["model.usda"])
    for path in [*ASSETS.glob("*.usda"), *folder.glob("*.usd[az]")]:
        run("usdchecker", path)
    for path in [folder / "shot.usdz", folder / "flat.usda"]:
        flattened = run("usdcat", "--flatten", path)
        assert 'rel physics:body1 = </Hall/Door>' in flattened
        assert 'token visibility = "invisible"' in flattened
    assert "texCoord2f[] primvars:st" in run("usdcat", folder / "panel.usdz")
    revised = run("usdcat", folder / "revised.usda")
    assert "float2[] primvars:st" in revised
    assert "custom uint64 inventory:id = 9007199254740993" in revised
    assert 'token visibility = "invisible"' in revised
    print("Static USD interchange checks passed")


if __name__ == "__main__":
    (ROOT / "temp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="usd-", dir=ROOT / "temp") as location:
        verify(Path(location))
