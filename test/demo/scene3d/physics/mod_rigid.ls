import physics: lambda.physics

// The demo and interoperability fixture share one authored physics scene.
pub let scene = <scene3d id:"world",width:720,height:440,camera:"main",background:"#202936",
            *[physics.world({state:'playing'}),
              <camera id:"main",type:'perspective',position:[6.0,4.0,8.0],target:[0.0,1.0,0.0]>,
              <light type:'ambient',intensity:0.4>,
              <light type:'directional',position:[3.0,5.0,4.0],intensity:0.8>,
              physics.body("floor",[physics.collider("floor-shape",'box',{size:[10.0,0.2,10.0],friction:0.7}),
                <mesh <geometry type:'box',size:[10.0,0.2,10.0]><material type:'lambert',color:"#64748b">>],
                {type:'fixed',position:[0.0,-0.1,0.0]}),
              for (i in 0 to 2) physics.body("box-"++string(i),[
                physics.collider("shape-"++string(i),'box',{size:[1.0,1.0,1.0],friction:0.6,restitution:0.15}),
                <mesh <geometry type:'box',size:[1.0,1.0,1.0]>
                    <material type:'lambert',color:["#60a5fa","#34d399","#fbbf24"][i]>>],
                {position:[float(i)-1.0,3.0+float(i),0.0]})]
        >
