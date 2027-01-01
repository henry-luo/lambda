// D9.3.4 / D10.1.11v2: schema policy belongs to lambda.physics. No world starts on import.
import physics: lambda.physics
import u: lambda.scene.usd_layer
import geo: lambda.scene.usd_geometry
import tr: lambda.scene.transform

let kinds={PhysicsFixedJoint:'fixed',PhysicsRevoluteJoint:'hinge',PhysicsPrismaticJoint:'prismatic',
    PhysicsSphericalJoint:'spherical',PhysicsDistanceJoint:'distance'}
pub let velocity_keys={'linear-velocity':"physics:velocity",'angular-velocity':"physics:angularVelocity"}
fn world_vector(stage,v) array => if (stage.up=="Z") [v[0],v[2],0-v[1]] else v
pub fn velocity(stage,key,v) array {
    let local=if (stage.up=="Z") [v[0],0-v[2],v[1]] else v;
    if (key=="linear-velocity") local/stage.units else local*(180/math.pi)
}
fn rigid(o) bool^ => o!=null and contains(o.apis,"PhysicsRigidBodyAPI")^
fn collides(o) bool^ => contains(o.apis,"PhysicsCollisionAPI")^ and o.v["physics:collisionEnabled"]!=false
fn owner(stage,o) string^ {
    if (rigid(o)^) o.path else if (o.parent=="") "" else owner(stage,stage.objects[o.parent])^
}
fn body_id(stage,path) string^ {
    if (path==null or path=="") "world-anchor"
    else if (stage.ids[path]==null) raise error("USD Physics: missing target "++path)
    else "body-"++stage.ids[path]
}
fn frame(axis) array => if (axis=="Y") tr.quaternion_axis_angle([0,0,1],math.pi/2)
    else if (axis=="Z") tr.quaternion_axis_angle([0,1,0],0-math.pi/2) else [0,0,0,1]
fn joint(stage,o) element^ {
    let v=o.v,k=kinds[o.schema]
    let a=body_id(stage,u.seq(v["physics:body0"])[0])^,b=body_id(stage,u.seq(v["physics:body1"])[0])^
    let scale=if (k=='hinge') math.pi/180 else stage.units
    let lower=v[if (k=='distance') "physics:minDistance" else "physics:lowerLimit"]
    let upper=v[if (k=='distance') "physics:maxDistance" else "physics:upperLimit"]
    let orient=frame(v["physics:axis"])
    let valid=if (k==null or ((lower==null)!=(upper==null)) or v["physics:coneAngle0"]!=null or
        any([for (x in o.apis) starts_with(x,"PhysicsDriveAPI")^])) raise error("USD Physics: unsupported constraint "++o.path)
    let limits=if (lower==null) {} else if (k=='distance' and lower==upper) {length:lower*scale}
        else {limits:true,'lower-limit':lower*scale,'upper-limit':upper*scale};
    physics.joint(stage.ids[o.path],k,a,b,{*:limits,
        'anchor-a':u.fallback(v["physics:localPos0"],geo.zero)*stage.units,
        'anchor-b':u.fallback(v["physics:localPos1"],geo.zero)*stage.units,
        'quaternion-a':tr.quaternion_multiply(geo.quaternion(v["physics:localRot0"]),orient),
        'quaternion-b':tr.quaternion_multiply(geo.quaternion(v["physics:localRot1"]),orient)})
}
fn shape(o,scale,mode) map^ {
    let v=o.v
    let approx=u.fallback(v["physics:approximation"],"none")
    if (o.schema=="Cube") {shape:'box',size:geo.geometry(o,scale)^.size}
    else if (o.schema=="Sphere") {shape:'sphere',radius:u.fallback(v.radius,1)*scale}
    else if (o.schema=="Capsule") {shape:'capsule',radius:u.fallback(v.radius,0.5)*scale,height:u.fallback(v.height,1)*scale}
    else if (o.schema=="Mesh" and approx=="convexHull") {shape:'convex',vertices:[for (p in v.points) p*scale]}
    else if ((o.schema=="Mesh" or o.schema=="NurbsPatch") and mode!='dynamic' and approx=="none") {
        let g=geo.buffer(geo.geometry(o,scale)^,{tolerance:0.001,angle:0.08})^;
        {shape:'mesh',vertices:g.positions,indices:g.indices,density:0.0,'double-sided':v.doubleSided==true}
    } else raise error("USD Physics: unsupported collider or dynamic triangle mesh at "++o.path)
}
fn collider(stage,o,poses,parent,mode) map^ {
    let v=o.v
    let mat=stage.objects[u.fallback(v["material:binding:physics"],v["material:binding"])].v
    let sf=mat["physics:staticFriction"], df=mat["physics:dynamicFriction"]
    let d=u.fallback(v["physics:density"],u.fallback(stage.objects[parent].v["physics:density"],mat["physics:density"]))
    let m=tr.multiply(tr.inverse(poses[parent])^,poses[o.path])^
    let pose=geo.pose(m)^
    let world_scale=geo.pose(poses[o.path])^.scale
    let box=if (o.schema=="Cube" and world_scale!=null) {size:geo.geometry(o,stage.units)^.size*world_scale} else {}
    let valid=if (pose.matrix!=null or (pose.scale!=null and o.schema!="Cube") or (sf!=null and df!=null and sf!=df))
        raise error("USD Physics: nonrigid collider or unequal friction at "++o.path)
    let q=if (o.schema!="Capsule" or v.axis=="Y") pose.quaternion else
        tr.quaternion_multiply(pose.quaternion,if (v.axis=="X") tr.quaternion_axis_angle([0,0,1],0-math.pi/2)
            else tr.quaternion_axis_angle([1,0,0],math.pi/2));
    {id:"collider-"++stage.ids[o.path],position:pose.position,quaternion:q,
        density:if (d==null or d==0) 1000.0 else d*stage.mass/(stage.units**3),
        friction:u.fallback(df,u.fallback(sf,0.5)),restitution:u.fallback(mat["physics:restitution"],0.0),
        *:shape(o,stage.units,mode)^,*:box}
}
fn body(stage,poses,path,shapes) map^ {
    let o=stage.objects[path],v=o.v
    let pose=geo.pose(poses[path])^
    let mode=if (not rigid(o)^ or v["physics:rigidBodyEnabled"]==false) 'fixed'
        else if (v["physics:kinematicEnabled"]==true) 'kinematic-position' else 'dynamic'
    let valid=if ((pose.scale!=null and (o.schema!="Cube" or any([for (x in pose.scale) x<=0]))) or
        pose.matrix!=null or (v["physics:mass"]!=null and v["physics:mass"]!=0) or
        v["physics:diagonalInertia"]!=null or v["physics:centerOfMass"]!=null or v["physics:principalAxes"]!=null)
        raise error("USD Physics: nonrigid body or explicit mass properties at "++path)
    let cols=[for (s in shapes where s.parent==path) collider(stage,s.obj,poses,path,mode)^];
    {id:body_id(stage,path)^,type:mode,colliders:cols,
        'linear-velocity':world_vector(stage,u.fallback(v["physics:velocity"],geo.zero))*stage.units,
        'angular-velocity':world_vector(stage,u.fallback(v["physics:angularVelocity"],geo.zero))*(math.pi/180.0)}
}
pub fn project(stage,poses) map^ {
    let worlds=[for (o in stage.items where o.schema=="PhysicsScene") o]
    let unsupported=[for (o in stage.items where o.schema=="PhysicsCollisionGroup" or
        any([for (x in o.apis) starts_with(x,"PhysicsArticulation")^ or x=="PhysicsFilteredPairsAPI"]) or
        o.v["physics:simulationOwner"]!=null) o.path]
    let checked=if (len(unsupported)>0) raise error("USD Physics: unsupported filtering, articulation or ownership at "++unsupported[0])
        else if (len(worlds)>1) raise error("USD Physics: ambiguous simulation worlds")
    let scene=worlds[0].v
    let dir=u.fallback(scene["physics:gravityDirection"],geo.zero)
    let norm=sqrt(sum(dir*dir))
    let mag=if (scene["physics:gravityMagnitude"]==null) 9.81 else scene["physics:gravityMagnitude"]*stage.units
    let gravity=if (norm==0) [0,0-mag,0] else world_vector(stage,dir)*(mag/norm)
    let shapes=[for (o in stage.items where collides(o)^)
        (let path=owner(stage,o)^,{obj:o,parent:if (path=="") o.path else path})]
    let paths=unique([*[for (s in shapes) s.parent],*[for (o in stage.items where rigid(o)^) o.path]])
    let bodies=map([for (p in paths) (p,body(stage,poses,p,shapes)^)])
    let joints=[for (o in stage.items where starts_with(u.fallback(o.schema,""),"Physics")^ and ends_with(o.schema,"Joint")^ and o.v["physics:jointEnabled"]!=false) joint(stage,o)^]
    let anchor=if (any([for (j in joints) j["body-a"]=="world-anchor" or j["body-b"]=="world-anchor"]))
        [physics.body("world-anchor",[],{type:'fixed'})] else [];
    {bodies:bodies,nodes:[physics.world({gravity:gravity}),*anchor,*joints]}
}
// Return typed USD declarations for a canonical metre / kilogram export.
// Offset and compound shapes need separate collision prims to retain each local frame.
pub fn separate(b,g) bool^ {
    let c=b.colliders[0]
    if (c==null or b.type=='collider') false
    else len(b.colliders)>1 or c.position!=null or c.quaternion!=null or c.rotation!=null or
        (g!=null and (g.type!='box' or c.shape!='box' or not all([for (i in 0 to 2) c.size[i]==g.size[i]])))
}
pub fn child(c,i) element^ {
    let g=if (c.shape=='mesh') <geometry type:'buffer',positions:c.vertices,indices:c.indices>
        else if (contains(['box','sphere','capsule'],c.shape)^) <geometry *:c> else raise error("USD Physics: unsupported collision shape");
    <mesh name:"Collider_"++string(i),physics:{type:'collider',colliders:[c]},visible:false,
        position:c.position,rotation:c.rotation,quaternion:c.quaternion,g>
}
pub fn declarations(body,compound=false) map^ {
    let c=if (not compound) body.colliders[0], dynamic=body.type!='fixed' and body.type!='collider'
    let valid=if (body.type=='kinematic-velocity' or c.sensor==true) raise error("USD Physics: unsupported velocity-driven target or sensor")
    let density=if (c==null or c.shape=='mesh') null else u.fallback(c.density,1.0)
    let material=[*if (c.friction==null) [] else [["float","physics:staticFriction",c.friction],["float","physics:dynamicFriction",c.friction]],
        *if (c.restitution==null) [] else [["float","physics:restitution",c.restitution]]]
    let apis=[*if (dynamic or compound) ["PhysicsRigidBodyAPI"] else [],*if (c!=null) ["PhysicsCollisionAPI"] else [],
        *if (density!=null and density>0) ["PhysicsMassAPI"] else []];
    {apis:apis,material:material,fields:[*if (compound and not dynamic) [["bool","physics:rigidBodyEnabled",false]] else [],
        *if (body.type=='kinematic-position') [["bool","physics:kinematicEnabled",true]] else [],
        *if (body["linear-velocity"]!=null) [["vector3f","physics:velocity",body["linear-velocity"]]] else [],
        *if (body["angular-velocity"]!=null) [["vector3f","physics:angularVelocity",body["angular-velocity"]*(180/math.pi)]] else [],
        *if (density!=null and density>0) [["float","physics:density",density]] else []]}
}

pub fn joint_schema(kind) string^ {
    let matches=[for (schema,k in kinds where k==kind) string(schema)];
    if (len(matches)==1) matches[0] else raise error("USD Physics: unsupported joint")
}
pub fn joint_fields(n,targets) array^ {
    let factor=if (n.type=='hinge') 180/math.pi else 1
    let endpoints=[for (i,end in ["a","b"],let id=n["body-"++end],let p=targets[id],
        let q=n["quaternion-"++end],let pos=n["anchor-"++end],let k=string(i),
        let valid=if (p==null and id!="world-anchor") raise error("USD Physics: unresolved joint target"))
        *[*if (p==null) [] else [["rel","physics:body"++k,p]],
          *if (pos==null) [] else [["point3f","physics:localPos"++k,pos]],
          *if (q==null) [] else [["quatf","physics:localRot"++k,[q[3],q[0],q[1],q[2]]]]]]
    let bounds=if (n.type=='distance' and n.length!=null)
        [["float","physics:minDistance",n.length],["float","physics:maxDistance",n.length]]
        else if (n.limits!=true) [] else
        [["float",if (n.type=='distance') "physics:minDistance" else "physics:lowerLimit",n["lower-limit"]*factor],
         ["float",if (n.type=='distance') "physics:maxDistance" else "physics:upperLimit",n["upper-limit"]*factor]];
    [*endpoints,*bounds]
}
pub fn gravity_fields(n) array^ {
    let v=u.fallback(n.gravity,[0,-9.81,0]),m=sqrt(sum(v*v));
    [["vector3f","physics:gravityDirection",if (m==0) [0,-1,0] else v/m],["float","physics:gravityMagnitude",m]]
}
