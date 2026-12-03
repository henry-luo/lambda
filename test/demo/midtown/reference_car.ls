// Bounds are measured from the GLBs using their authored node transforms;
// scale and offsets follow Downtown Driving's 4.65 m footprint and ground alignment.
import s: lambda.scene
import resources: ~~.resources

pub let CARS = [
    {id: "rubicon", label: "Jeep Rubicon", file: "rubicon.glb", paint: "vehicle_generic_smallspecmap_PRIMARY.004",
        scale: 0.95172099, offset: [-0.000029, -0.001953, -0.047557]},
    {id: "porsche", label: "Porsche 911 Carrera 4S", file: "porsche-911.glb", paint: "paint",
        scale: 0.90285628, offset: [0.013800, 0.571069, -0.023938]},
    {id: "chevelle", label: "1970 Chevrolet Chevelle SS", file: "chevelle-ss-paint.glb", paint: "CarPaint",
        scale: 92.65809331, offset: [-0.001617, -0.001343, 0.142386]},
    {id: "commander", label: "Jeep Grand Commander", file: "grand-commander.glb", paint: "JGCCarPaint_AO1",
        scale: 94.96670744, offset: [0.0, 0.819772, -0.001639]}]

pub fn find(id) => ([for (car in CARS where car.id == id) car] ++ [null])[0]
pub fn load(car) element^ => s.load(url_resolve(resources.entry_uri()^, "assets/cars/" ++ car.file)^,
    // `visible` is also read through the DOM string attribute API.
    {id: car.id, lights: false, transform: {visible: "true", position: car.offset, scale: [car.scale, car.scale, car.scale]}})
