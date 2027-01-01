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
fn drive_axis(kind) string^ => if (kind=='hinge') "angular" else if (kind=='prismatic') "linear"
    else raise error("USD Physics: drive needs a hinge or slider")
fn drive(stage,o,k,component,multi=false) map^ {
    let apis=[for (x in o.apis where starts_with(x,"PhysicsDriveAPI:")^ and (not multi or x=="PhysicsDriveAPI:"++component)) x]
    if (len(apis)==0) {} else {
        let axis=if (component==null) drive_axis(k)^ else component
        let prefix="drive:"++axis++":physics:"
        let v=o.v
        let mode=u.fallback(v[prefix++"type"],"force")
        let valid=if (len(apis)!=1 or apis[0]!="PhysicsDriveAPI:"++axis or
            not contains(["force","acceleration"],mode)^) raise error("USD Physics: unsupported drive at "++o.path)
        let distance=if (k=='hinge') math.pi/180 else stage.units
        let effort=stage.mass*stage.units*(if (k=='hinge') stage.units else 1)
        let gain=if (mode=="acceleration") 1 else effort/distance
        let stiffness=u.fallback(v[prefix++"stiffness"],0)*gain
        let damping=u.fallback(v[prefix++"damping"],0)*gain
        let max_force=v[prefix++"maxForce"];
        if (stiffness==0 and damping==0) {} else {motor:true,'motor-acceleration':mode=="acceleration",stiffness:stiffness,damping:damping,
            'motor-max-force':if (max_force==null or max_force==inf) 1.7976931348623157e308 else max_force*effort,
            'motor-target':u.fallback(v[prefix++"targetPosition"],0)*distance,
            'motor-speed':u.fallback(v[prefix++"targetVelocity"],0)*distance}
    }
}
fn attachment(stage,v,i,orient) map^ {
    let key=string(i)
    let refs=u.seq(v["physics:body"++key])
    let valid=if (len(refs)>1) raise error("USD Physics: ambiguous joint endpoint")
    let q=tr.quaternion_multiply(geo.quaternion(v["physics:localRot"++key]),orient)
    let p=u.fallback(v["physics:localPos"++key],geo.zero)*stage.units
    let fixed=len(refs)==0;
    {id:body_id(stage,refs[0])^,p:if (fixed) world_vector(stage,p) else p,
        q:if (fixed and stage.up=="Z") tr.quaternion_multiply(tr.quaternion_axis_angle([1,0,0],0-math.pi/2),q) else q}
}
// A generic joint can reduce exactly to a native joint when its locked
// components leave one axis, no axes, or unrestricted rotation.
let components=["transX","transY","transZ","rotX","rotY","rotZ"]
let axis_keys=["x","y","z","rx","ry","rz"]
fn constraint(stage,o) map^ {
    let applied=[for (x in o.apis where starts_with(x,"PhysicsLimitAPI:")^) slice(x,16)]
    if (o.schema!="PhysicsJoint") {
        let check=if (len(applied)!=0) raise error("USD Physics: unexpected component limits at "++o.path);
        {kind:kinds[o.schema],axis:o.v["physics:axis"]}
    } else {
        let drives=[for (x in o.apis where starts_with(x,"PhysicsDriveAPI:")^) slice(x,16)]
        let valid=if (any([for (x in [*applied,*drives]) not contains(components,x)^]))
            raise error("USD Physics: unknown joint component at "++o.path)
        let all_axes=[for (i,x in components,let prefix="limit:"++x++":physics:",let enabled=contains(applied,x)^,
            let lo=if (enabled) u.fallback(o.v[prefix++"low"],-inf) else -inf,
            let hi=if (enabled) u.fallback(o.v[prefix++"high"],inf) else inf
            ) {index:i,key:x,low:lo,high:hi}]
        let free=[for (c in all_axes where (c.low<=c.high)^) c]
        let simple=len(drives)==0 or (len(drives)==1 and len(free)==1 and drives[0]==free[0].key)
        if (simple and len(free)==0) {kind:'fixed'} else if (simple and len(drives)==0 and len(free)==3 and all([for (c in free)
            starts_with(c.key,"rot")^ and c.low== -inf and c.high==inf])) {kind:'spherical'}
        else if (simple and len(free)==1 and ((free[0].low== -inf)==(free[0].high==inf))) {
            let axis=free[0].key;
            {kind:if (starts_with(axis,"rot")) 'hinge' else 'prismatic',component:axis,
                axis:slice(axis,len(axis)-1),low:free[0].low,high:free[0].high}
        } else {
            let axes=map([for (c in all_axes,let angular=c.index>=3,let factor=if (angular) math.pi/180 else stage.units,
                let bounds=if ((c.low>c.high)^) {'lower-limit':0,'upper-limit':0} else
                    {*:if (c.low== -inf) {} else {'lower-limit':c.low*factor},
                     *:if (c.high==inf) {} else {'upper-limit':c.high*factor}},
                let motor=drive(stage,o,if (angular) 'hinge' else 'prismatic',c.key,true)^
                where len(bounds)>0 or len(motor)>0)
                (axis_keys[c.index],{*:bounds,*:motor})]);
            {kind:'six-dof',axes:axes}
        }
    }
}
fn joint(stage,o,articulated) element^ {
    let v=o.v,c=constraint(stage,o)^,k=c.kind
    let scale=if (k=='hinge') math.pi/180 else stage.units
    let low=if (c.component!=null) c.low else v[if (k=='distance') "physics:minDistance" else "physics:lowerLimit"]
    let high=if (c.component!=null) c.high else v[if (k=='distance') "physics:maxDistance" else "physics:upperLimit"]
    let lower=if (low!= -inf) low
    let upper=if (high!=inf) high
    let cone=v["physics:coneAngle0"], second=v["physics:coneAngle1"]
    let limited=k=='spherical' and cone!=null and cone>0
    let valid=if (k==null or ((lower==null)!=(upper==null)) or (cone!=second) or
        not contains(["X","Y","Z"],u.fallback(c.axis,"X"))^)
        raise error("USD Physics: unsupported constraint or elliptical cone at "++o.path)
    let limits=if (limited) {'cone-angle':cone*math.pi/180} else if (lower==null) {}
        else if (k=='distance' and lower==upper) {length:lower*scale}
        else {limits:true,'lower-limit':lower*scale,'upper-limit':upper*scale}
    let orient=frame(c.axis)
    let a=attachment(stage,v,0,orient)^,b=attachment(stage,v,1,orient)^
    let positive=if (any([for (x in [v["physics:breakForce"],v["physics:breakTorque"]] where x!=null) x<=0]))
        raise error("USD Physics: nonpositive break threshold at "++o.path)
    let breaks=map([for (i,key in ["breakForce","breakTorque"],let x=v["physics:"++key] where x!=null and x!=inf)
        (if (i==0) "break-force" else "break-torque",x*stage.mass*(stage.units**(1+i)))]);
    physics.joint(stage.ids[o.path],if (limited) 'cone-twist' else k,a.id,b.id,
        {*:limits,*:breaks,*:if (k=='six-dof') {axes:c.axes} else drive(stage,o,k,c.component)^,
        articulated:articulated,enabled:v["physics:jointEnabled"]!=false,
        'collide-connected':v["physics:collisionEnabled"]==true,
        'anchor-a':a.p,'anchor-b':b.p,'quaternion-a':a.q,'quaternion-b':b.q})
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
// Collapse equivalent colliders to a shared bit. The native test requires both
// filters to admit the other membership, so a one-way denial is symmetric.
fn collection(stage,g) array^ {
    let v=g.v, prefix="collection:colliders:"
    let include=u.seq(v[prefix++"includes"]),exclude=u.seq(v[prefix++"excludes"])
    let mode=u.fallback(v[prefix++"expansionRule"],"expandPrims")
    let check=if (not contains(["explicitOnly","expandPrims","expandPrimsAndProperties"],mode)^ or
        v[prefix++"membershipExpression"]!=null or v["physics:mergeGroupName"]!=null or
        any([for (p in [*include,*exclude]) stage.objects[p]==null]))
        raise error("USD Physics: unsupported collider collection at "++g.path);
    [for (o in stage.items where collides(o)^ and
        (v[prefix++"includeRoot"]==true or any([for (p in include) if (mode=="explicitOnly") o.path==p else u.beneath(o.path,p)^])) and
        not any([for (p in exclude) u.beneath(o.path,p)^])) o.path]
}
fn filter_rules(stage,shapes) array^ {
    let groups=[for (o in stage.items where o.schema=="PhysicsCollisionGroup") o]
    let members=map([for (g in groups) (g.path,collection(stage,g)^)])
    let filters=[for (g in groups,let targets=u.seq(g.v["physics:filteredGroups"]),let invert=g.v["physics:invertFilteredGroups"]==true,
        let valid=if (any([for (t in targets) members[t]==null])) raise error("USD Physics: unresolved group at "++g.path)
        where invert or len(targets)^>0)
        {sources:members[g.path],targets:[for (t in targets) *members[t]],invert:invert}]
    let pairs=[for (o in stage.items where contains(o.apis,"PhysicsFilteredPairsAPI")^)
        (let refs=u.seq(o.v["physics:filteredPairs"]),
         let check=if (any([for (p in [o.path,*refs]) not any([for (s in shapes) p==s.obj.path or p==s.parent])]))
             raise error("USD Physics: unresolved collision pair at "++o.path),
         {sources:[for (s in shapes where o.path==s.obj.path or o.path==s.parent) s.obj.path],
          targets:[for (s in shapes where contains(refs,s.parent)^ or contains(refs,s.obj.path)^) s.obj.path],invert:false})];
    [*filters,*pairs]
}
fn collision_masks(stage,shapes) map^ {
    let rules=filter_rules(stage,shapes)^
    if (len(rules)==0) {} else {
        let rows=[for (s in shapes,let path=s.obj.path,let flags=[for (r in rules)
            [contains(r.sources,path)^,contains(r.targets,path)^!=r.invert]])
            {path:path,flags:flags,key:format(flags,'json')^}]
        let classes=[for (row in rows group by row.key as k into group)
            {flags:group[0].flags,paths:[for (x in group) x.path]}]
        let check=if (len(classes)>32) raise error("USD Physics: more than 32 collision classes")
        let masks=[for (i,c in classes,let allowed=[for (j,t in classes where
            not any([for (k,f in c.flags) f[0] and t.flags[k][1]])) 2**j])
            {membership:2**i,filter:sum([0,*allowed])}];
        map([for (i,c in classes) for (p in c.paths) (p,masks[i])])
    }
}
// Match the solver's analytic collider volumes. A single mass fixes the
// density without overriding the inertia tensor computed from that shape.
fn volume(c) number^ {
    if (c.shape=='box') c.size[0]*c.size[1]*c.size[2]
    else if (c.shape=='sphere' or c.shape=='capsule')
        math.pi*c.radius*c.radius*(4*c.radius/3+u.fallback(c.height,0))
    else raise error("USD Physics: explicit mass needs an analytic collider")
}
fn body(stage,poses,path,shapes,masks) map^ {
    let o=stage.objects[path],v=o.v
    let pose=geo.pose(poses[path])^
    let mode=if (not rigid(o)^ or v["physics:rigidBodyEnabled"]==false) 'fixed'
        else if (v["physics:kinematicEnabled"]==true) 'kinematic-position' else 'dynamic'
    let valid=if ((pose.scale!=null and (o.schema!="Cube" or any([for (x in pose.scale) x<=0]))) or
        pose.matrix!=null or
        v["physics:diagonalInertia"]!=null or v["physics:centerOfMass"]!=null or v["physics:principalAxes"]!=null)
        raise error("USD Physics: nonrigid body or explicit mass properties at "++path)
    let cols=[for (s in shapes where s.parent==path)
        {*:collider(stage,s.obj,poses,path,mode)^,*:if (masks[s.obj.path]==null) {} else {groups:masks[s.obj.path]}}]
    let mass=u.fallback(v["physics:mass"],0)*stage.mass
    let check=if (mass<0 or (mass>0 and len(cols)!=1) or any([for (s in shapes where s.parent==path and s.obj.path!=path)
            u.fallback(s.obj.v["physics:mass"],0)!=0])) raise error("USD Physics: ambiguous mass distribution at "++path)
    let colliders=if (mass==0) cols else [{*:cols[0],density:mass/volume(cols[0])^}];
    {id:body_id(stage,path)^,type:mode,colliders:colliders,
        'linear-velocity':world_vector(stage,u.fallback(v["physics:velocity"],geo.zero))*stage.units,
        'angular-velocity':world_vector(stage,u.fallback(v["physics:angularVelocity"],geo.zero))*(math.pi/180.0)}
}
// Roots can be on a link, a world joint, or an enclosing group. Follow
// body relationships across namespace boundaries, never across the world.
fn articulation_links(stage,joints) array^ {
    let roots=[for (o in stage.items where contains(o.apis,"PhysicsArticulationRootAPI")^) o.path]
    if (len(roots)==0) { return [] } else {
        let edges=[for (o in joints where o.v["physics:excludeFromArticulation"]!=true)
            {path:o.path,ends:[*u.seq(o.v["physics:body0"]),*u.seq(o.v["physics:body1"])]}]
        var links=unique([for (e in edges) for (p in e.ends where any([for (r in roots) u.beneath(p,r)^ or u.beneath(e.path,r)^])) p])
        var prior=-1
        while (prior!=len(links)) {
            prior=len(links)
            links=unique([*links,*[for (e in edges where any([for (p in e.ends) contains(links,p)^])) *e.ends]])
        }
        return [for (e in edges where any([for (p in e.ends) contains(links,p)^])) e.path]
    }
}
pub fn project(stage,poses,options={}) map^ {
    let worlds=[for (o in stage.items where o.schema=="PhysicsScene") o]
    let unsupported=[for (o in stage.items where o.v["physics:simulationOwner"]!=null) o.path]
    let checked=if (len(unsupported)>0) raise error("USD Physics: unsupported simulation ownership at "++unsupported[0])
        else if (len(worlds)>1) raise error("USD Physics: ambiguous simulation worlds")
    let scene=worlds[0].v
    let dir=u.fallback(scene["physics:gravityDirection"],geo.zero)
    let norm=sqrt(sum(dir*dir))
    let mag=if (scene["physics:gravityMagnitude"]==null) 9.81 else scene["physics:gravityMagnitude"]*stage.units
    let gravity=if (norm==0) [0,0-mag,0] else world_vector(stage,dir)*(mag/norm)
    let shapes=[for (o in stage.items where collides(o)^)
        (let path=owner(stage,o)^,{obj:o,parent:if (path=="") o.path else path})]
    let paths=unique([*[for (s in shapes) s.parent],*[for (o in stage.items where rigid(o)^) o.path]])
    let masks=collision_masks(stage,shapes)^
    let bodies=map([for (p in paths) (p,body(stage,poses,p,shapes,masks)^)])
    let specs=[for (o in stage.items where starts_with(u.fallback(o.schema,""),"Physics")^ and ends_with(o.schema,"Joint")^) o]
    let linked=articulation_links(stage,specs)^
    let joints=[for (o in specs) joint(stage,o,contains(linked,o.path)^)^]
    let anchor=if (any([for (j in joints) j["body-a"]=="world-anchor" or j["body-b"]=="world-anchor"]))
        [physics.body("world-anchor",[],{type:'fixed'})] else [];
    {bodies:bodies,nodes:[physics.world({gravity:gravity,*:if (options.solver==null) {} else {solver:options.solver}}),*anchor,*joints]}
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
    let valid=if (body.type=='kinematic-velocity' or c.sensor==true or c.groups!=null) raise error("USD Physics: unsupported velocity-driven target, sensor or raw collision mask")
    let density=if (c==null or c.shape=='mesh') null else u.fallback(c.density,1.0)
    let material=[*if (c.friction==null) [] else [["float","physics:staticFriction",c.friction],["float","physics:dynamicFriction",c.friction]],
        *if (c.restitution==null) [] else [["float","physics:restitution",c.restitution]]]
    // A shapeless fixed anchor still needs a body schema to survive projection.
    let anchored=compound or (body.type=='fixed' and c==null)
    let apis=[*if (dynamic or anchored) ["PhysicsRigidBodyAPI"] else [],*if (c!=null) ["PhysicsCollisionAPI"] else [],
        *if (density!=null and density>0) ["PhysicsMassAPI"] else []];
    {apis:apis,material:material,fields:[*if (anchored and not dynamic) [["bool","physics:rigidBodyEnabled",false]] else [],
        *if (body.type=='kinematic-position') [["bool","physics:kinematicEnabled",true]] else [],
        *if (body["linear-velocity"]!=null) [["vector3f","physics:velocity",body["linear-velocity"]]] else [],
        *if (body["angular-velocity"]!=null) [["vector3f","physics:angularVelocity",body["angular-velocity"]*(180/math.pi)]] else [],
        *if (density!=null and density>0) [["float","physics:density",density]] else []]}
}

fn components_for(n) array^ {
    let axes=[for (i,key in axis_keys,let a=n.axes[key] where a!=null)
        {name:components[i],angular:i>=3,axis:a,limited:a["lower-limit"]!=null or a["upper-limit"]!=null}]
    let valid=if (len(axes)!=len(n.axes)) raise error("USD Physics: unknown axis");
    axes
}
pub fn joint_apis(n) array^ => if (n.type=='six-dof') [for (c in components_for(n)^)
    *[*if (c.limited) ["PhysicsLimitAPI:"++c.name] else [],
      *if (c.axis.motor==true or c.axis["motor-target"]!=null) ["PhysicsDriveAPI:"++c.name] else []]]
    else if (n.motor==true) ["PhysicsDriveAPI:"++drive_axis(n.type)^] else []
fn drive_fields(n,component=null,angular=false) array^ {
    if (n.motor!=true and (component==null or n["motor-target"]==null)) [] else {
        let prefix="drive:"++(if (component!=null) component else drive_axis(n.type)^)++":physics:"
        let factor=if (angular or n.type=='hinge') 180/math.pi else 1
        let acceleration=n["motor-acceleration"]==true
        let gain=if (acceleration) 1 else factor
        let valid=if (n["motor-target"]==null) raise error("USD Physics: ideal velocity motor needs explicit drive gains and target");
        [["uniform token",prefix++"type",if (acceleration) "acceleration" else "force"],
            ["float",prefix++"targetPosition",n["motor-target"]*factor],
            ["float",prefix++"targetVelocity",u.fallback(n["motor-speed"],0)*factor],
            ["float",prefix++"stiffness",u.fallback(n.stiffness,0)/gain],
            ["float",prefix++"damping",u.fallback(n.damping,0)/gain],
            *if (n["motor-max-force"]>3.4028234663852886e38) [] else [["float",prefix++"maxForce",u.fallback(n["motor-max-force"],0)]]]
    }
}
pub fn joint_schema(kind) string^ {
    if (kind=='six-dof') { return "PhysicsJoint" }
    if (kind=='cone-twist') { return "PhysicsSphericalJoint" }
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
         ["float",if (n.type=='distance') "physics:maxDistance" else "physics:upperLimit",n["upper-limit"]*factor]]
    let checked=if (n.type=='cone-twist' and n.limits==true) raise error("USD Physics: spherical joints cannot limit twist")
    let axes=if (n.type!='six-dof') drive_fields(n)^ else [for (c in components_for(n)^,
        let prefix="limit:"++c.name++":physics:",let scale=if (c.angular) 180/math.pi else 1,
        let lo=c.axis["lower-limit"],let hi=c.axis["upper-limit"],let lock=lo==0 and hi==0)
        *[*if (lo==null) [] else [["float",prefix++"low",if (lock) 1 else lo*scale]],
          *if (hi==null) [] else [["float",prefix++"high",hi*scale]],*drive_fields(c.axis,c.name,c.angular)^]];
    [*endpoints,*bounds,*axes,
        *if (n["exclude-from-articulation"]==true) [["bool","physics:excludeFromArticulation",true]] else [],
        *if (n.type=='cone-twist') [for (i in 0 to 1) ["float","physics:coneAngle"++string(i),n["cone-angle"]*180/math.pi]] else [],
        *if (n.enabled==false) [["bool","physics:jointEnabled",false]] else [],
        *if (n["collide-connected"]==true) [["bool","physics:collisionEnabled",true]] else [],
        *[for (i,key in ["break-force","break-torque"] where n[key]!=null and n[key]>0)
            ["float",if (i==0) "physics:breakForce" else "physics:breakTorque",n[key]]]]
}
pub fn gravity_fields(n) array^ {
    let v=u.fallback(n.gravity,[0,-9.81,0]),m=sqrt(sum(v*v));
    [["vector3f","physics:gravityDirection",if (m==0) [0,-1,0] else v/m],["float","physics:gravityMagnitude",m]]
}
