// Pin the sixteen-species Scene3D atlas and cell layout.
import atlas: ~~.~~.demo.scene3d.butterflies.atlas
[hash(format(atlas.atlas(),'xml')^,'sha256')==b'C6883F3C8AC323FD9F4ABDF4DC67AA36B96340A261AF41E40DD0DC45B199DC1B',
 len(atlas.SPECIES)==16 and atlas.CELL==512.0 and atlas.GRID==4]
