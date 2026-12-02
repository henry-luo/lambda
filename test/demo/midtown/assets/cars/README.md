# Midtown vehicle model

`rubicon.glb` is the unmodified **Jeep Wrangler Adventure Rubicon | www.vecarz.com**
model by [vecarz](https://sketchfab.com/heynic), from its
[Sketchfab source](https://sketchfab.com/3d-models/jeep-wrangler-adventure-rubicon-wwwvecarzcom-aae5b65c544d40a4b8eaf95d907e67cd).
Its embedded metadata specifies [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/):
attribution is required, commercial use is prohibited, and adaptations must
be shared under the same license. The model was obtained from
[Downtown Driving 3D](https://github.com/Thimira-Hansana/Downtown-Driving-3D)
at commit `f1b34f47c6c7a9bbb7ff99d2ca88ab0a730b6c73`. The model file's
SHA-256 is `c06b3e9bf0671ed44dbb9a3df64ba1042d3fba3a49c07be3044c9e23795fea3f`.
The uploader's source attribution beyond the metadata has not been independently verified.

The following models also come from the same Downtown Driving 3D commit. Paint
is changed at runtime on the named body material. Credits and license details come from their embedded
glTF metadata. The uploaders' underlying model provenance has not been
independently verified.

| File | Model and author | License | SHA-256 |
| --- | --- | --- | --- |
| `porsche-911.glb` | [(FREE) Porsche 911 Carrera 4S](https://sketchfab.com/3d-models/free-porsche-911-carrera-4s-d01b254483794de3819786d93e0e1ebf), Karol Miklas | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) | `513f5ea2151248801f111d1a80f4af0e087e9defddc3cdc6fefcc3b08d399a4c` |
| `chevelle-ss.glb` | [1970 Chevrolet Chevelle SS 454](https://sketchfab.com/3d-models/1970-chevrolet-chevelle-ss-454-a27a86ba9e4b43dcaf9cb5806775dd7e), Ddiaz Design | [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/) | `c4ef6a4bf62a77a35cee359cd0d76eb141b511e3811b52a7d14c35c60d7d06d9` |
| `grand-commander.glb` | [2021 Jeep Grand Commander](https://sketchfab.com/3d-models/2021-jeep-grand-commander-k8-10ce4861ef62411183c185ca1998d1c2), Ddiaz Design | [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/) | `2a15cbcaf8fa0c1fcf0013b487fc342b0034c6adc9710797796ca11a9ea36178` |

The game loads `chevelle-ss-paint.glb` (SHA-256
`a9b0bf566ffd3b842c55bc71b4a5f92a84ec1e95774628adc6b23d2993c7b6c5`), a
CC BY-NC-SA 4.0 adaptation of `chevelle-ss.glb`. Its red body texture is
neutralized so swatches can change the body colour while keeping its stripes
and shading. `test/demo/js/tools/midtown/prepare_vehicle_paint.cjs` regenerates it using Node and
the `sharp` package. The other model files remain unmodified.
