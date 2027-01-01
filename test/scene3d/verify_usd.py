"""Reopen the static Scene3D fixtures and Lambda exports with independent USD tools."""
from pathlib import Path
import argparse
import json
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
    let office=usd.read_stage(root++"mounted.usda")^
    output(stage.flatten(office)^,"DEST/office.usda")^
    let tile=usd.read_stage(root++"tile.usda")^
    let revised=stage.change_fields(tile,tile.document.root,"/Tile",{visible:false})^
    output(usd.encode(room,'usdz')^,"DEST/shot.usdz")^
    output(stage.flatten(room)^,"DEST/flat.usda")^
    output(usd.encode(revised)^,"DEST/revised.usda")^
    output(<mesh name:"Panel",positions:[[0,0,0],[1,0,0],[0,1,0]],
        faces:[[0,1,2]],uvs:[[0,0],[1,0],[0,1]],subdivision:'loop',creases:[[0,1,2]]>,"DEST/panel.usdz")^
    let tex=input("test/scene3d/assets/pbr/checker.png",'binary')^
    let look=<scene <resources
        <texture id:"packed",src:"grid.png",'color-space':'linear','uv-transform':[0,-1,0,1,0,0]>
        <material id:"steel",type:'physical',metalness:0.9,roughness:0.4,
            'normal-texture':"packed",'metal-rough-texture':"packed">>
        <mesh name:"Plate",material:"steel",positions:[[0,0,0],[1,0,0],[0,1,0]],
            faces:[[0,1,2]],uvs:[[0,0],[1,0],[0,1]]>>
    output(usd.encode(look,'usdz',{resources:{'grid.png':tex}})^,"DEST/look.usdz")^
    let paint=<mesh name:"Badge",positions:[[-1,-1,0],[1,-1,0],[0,1,0]],faces:[[0,1,2]],
        <material type:'graph',nodes:[{id:"pigment",op:'mix',a:[1,0,0],b:[0,1,0],weight:1}],
            surface:{color:[0,0,0],emissive:"pigment"}>>
    output(usd.encode(paint,'usdz')^,"DEST/program.usdz")^
    let ramp=<mesh name:"Gradient",positions:[[-1,-1,0],[1,-1,0],[0,1,0]],faces:[[0,1,2]],
        uvs:[[0,0],[1,0],[0.5,1]],
        <material type:'graph',id:"ramp",resolution:8,
            nodes:[{id:"u",op:'u'},{id:"paint",op:'multiply',a:[0,1,0],b:"u"}],
            surface:{color:"paint",roughness:0.4}>>
    output(usd.encode(ramp,'usdz')^,"DEST/ramp.usdz")^
    let rig=<scene articulation:true,<'rigid-body'  id:"arm",type:'dynamic',<collider shape:'sphere',radius:1>>
        <joint id:"drive",type:'hinge','body-a':"world-anchor",'body-b':"arm",motor:true,
            'motor-target':math.pi/2,stiffness:4,damping:1,'motor-max-force':10>>
    output(usd.from_scene(rig)^,"DEST/drive.usda")^
    let coupled=<scene articulation:true,rig[0];
        <joint id:"head",type:'six-dof','body-a':"world-anchor",'body-b':"arm",
            axes:{y:{'lower-limit':0},rx:{'motor-target':math.pi/4,stiffness:3,'motor-max-force':4}}>>
    output(usd.from_scene(coupled)^,"DEST/coupled.usda")^
}
"""


def run(*args, combined=False):
    result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True)
    if result.returncode or (args[0] == "usdchecker" and "Failed!" in result.stdout):
        raise RuntimeError(f"{args} failed\n{result.stdout}\n{result.stderr}")
    if result.stderr:
        print(result.stderr, end="")
    return result.stdout + result.stderr if combined else result.stdout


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


def verify_program(folder):
    # Exercise the ordinary PBR path and direct DOM input separately.
    script = folder / "gpu.ls"
    script.write_text("""
import usd: lambda.scene.usd
let asset=usd.load("DEST/program.usdz",{trustedShaders:true})^;
<html <body <scene id:"gpu",width:128,height:128,style:"display:block",camera:"eye",background:"#000000",
    <camera id:"eye",type:'orthographic',view_height:2.5,position:[0,0,4],target:[0,0,0]> asset>>>
""".replace("DEST", folder.relative_to(ROOT).as_posix()))
    events = folder / "pixels.json"
    events.write_text(json.dumps({
        "name": "Render portable surface in Radiant",
        "viewport": {"width": 256, "height": 256},
        "events": [{"type": "assert_surface", "source": "scene", "target": "#gpu",
                    "width": 128, "height": 128, "pixels": [[64, 64, 0, 255, 0], [0, 0, 0, 0, 0]]}]
    }))
    result = run("./lambda.exe", "view", script, "--event-file", events, "--headless", combined=True)
    assert "Result: PASS" in result, result

    # Real legacy effects need the draw material path as well as the compute
    # and postprocessing passes. Exercise their original pixel and state checks.
    fixtures = ROOT / "test/scene3d"
    for page, case in [
        ("effects-textures", "EffectsTexturesSvgRasterAndAlpha"),
        ("simulation-coupled", "CoupledSimulationsSampleLaterOnesAndStepInTimeOrder"),
        ("post-targets", "PostTargetsAreWrittenOnceAndSampledByLaterEffects"),
    ]:
        result = run("./lambda.exe", "view", fixtures / f"{page}.ls", "--event-file",
                     fixtures / "events" / f"{case}.json", "--headless", combined=True)
        assert "Result: PASS" in result, result

    # A serialized document cannot grant itself the script compatibility path.
    page = folder / "untrusted.html"
    denied = [
        '<mesh><geometry type="box" size="1 1 1"></geometry>'
        '<material type="shader" vertex="void main(){gl_Position=vec4(position,1.0);}" '
        'fragment="void main(){fragment_color=vec4(1.0);}"></material></mesh>',
        '<postprocessing><effect type="shader" fragment="void main(){fragment_color=vec4(1.0);}">'
        '</effect></postprocessing>',
        '<simulation id="raw" width="1" height="1"><variable name="x" '
        'shader="void main(){fragment_color=vec4(1.0);}"></variable></simulation>',
    ]
    events.write_text(json.dumps({
        "name": "Refuse executable Scene3D descriptions in HTML",
        "viewport": {"width": 256, "height": 256},
        "events": [{"type": "scene", "op": "snapshot", "target": "#gpu", "success": False,
                    "diagnostic": "shader source execution is disabled"}]
    }))
    for node in denied:
        page.write_text('<!doctype html><html><body><scene id="gpu" trustedShaders="true" '
                        'style="display:block;width:128px;height:128px">'
                        '<camera id="eye" type="perspective" position="0 0 4" target="0 0 0"></camera>'
                        + node + '</scene></body></html>')
        result = run("./lambda.exe", "view", page, "--event-file", events, "--headless", combined=True)
        assert "Result: PASS" in result, result


def verify(folder, gpu=False):
    script = folder / "write.ls"
    script.write_text(EXPORT.replace("DEST", folder.relative_to(ROOT).as_posix()))
    run("./lambda.exe", "run", script)
    check_archive(folder / "shot.usdz", ["shot.usda", "scene.usda"])
    check_archive(folder / "panel.usdz", ["model.usda"])
    check_archive(folder / "look.usdz", ["model.usda", "grid.png"])
    check_archive(folder / "ramp.usdz", ["model.usda", "graph_ramp.png"])
    with zipfile.ZipFile(folder / "ramp.usdz") as archive:
        assert archive.read("graph_ramp.png").startswith(b"\x89PNG")
        assert b"inputs:diffuseColor.connect" in archive.read("model.usda")
    for path in [*ASSETS.glob("*.usda"), *folder.glob("*.usd[az]")]:
        run("usdchecker", path)
    for path in [folder / "shot.usdz", folder / "flat.usda"]:
        flattened = run("usdcat", "--flatten", path)
        assert 'rel physics:body1 = </Hall/Door>' in flattened
        assert 'token visibility = "invisible"' in flattened
    panel = run("usdcat", folder / "panel.usdz")
    assert "texCoord2f[] primvars:st" in panel
    assert 'subdivisionScheme = "loop"' in panel and "creaseIndices = [0, 1]" in panel
    look = run("usdcat", folder / "look.usdz")
    assert "UsdTransform2d" in look and "inputs:normal.connect" in look
    assert "inputs:metallic.connect" in look and "inputs:roughness.connect" in look
    drive = run("usdcat", folder / "drive.usda")
    assert "drive:angular:physics:targetPosition = 90" in drive
    program = run("usdcat", folder / "program.usdz")
    assert 'info:id = "UsdPreviewSurface"' in program
    assert "lambda:glsl" not in program and "inputs:emissiveColor = (0, 1, 0)" in program
    coupled = run("usdcat", folder / "coupled.usda")
    assert 'PhysicsArticulationRootAPI' in coupled and 'PhysicsLimitAPI:transY' in coupled
    assert 'drive:rotX:physics:targetPosition = 45' in coupled
    # Check the same selected namespace, opinions and target order on both sides.
    for path in [ASSETS / "mounted.usda", folder / "office.usda"]:
        office = run("usdcat", "--flatten", path)
        assert 'def Sphere "Gloss"' in office and "double size = 8" in office
        assert 'string label = "strong"' in office and "int x = 3" in office and "int y = 7" in office
        lists = {"parts": ("Tray/C", "D", "A", "Renamed"), "priority": ("Tray/C", "A", "D")}
        for key, order in lists.items():
            targets = office.split(f"rel {key} = [", 1)[1].split("]", 1)[0]
            assert [t.strip() for t in targets.split(",") if t.strip()] == [
                f"</Office/Worktop/{p}>" for p in order]

    revised = run("usdcat", folder / "revised.usda")
    assert "float2[] primvars:st" in revised
    assert "custom uint64 inventory:id = 9007199254740993" in revised
    assert 'token visibility = "invisible"' in revised
    if gpu:
        verify_program(folder)
    print("Static USD interchange checks passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--gpu", action="store_true", help="Check graph pixels, legacy Lambda effects and HTML source rejection")
    args = parser.parse_args()
    (ROOT / "temp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="usd-", dir=ROOT / "temp") as location:
        verify(Path(location), args.gpu)
