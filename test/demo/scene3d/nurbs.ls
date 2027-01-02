import n: lambda.scene.nurbs
import tools: lambda.scene.nurbs_editor
import nav: ._navigation

let roof=n.patch({id:"Canopy",uVertexCount:3,vVertexCount:3,uOrder:3,vOrder:3,
    uKnots:[0,0,0,1,1,1],vKnots:[0,0,0,1,1,1],uRange:[0,1],vRange:[0,1],
    points:[for (x in -1 to 1,z in -1 to 1)
        [2.0*x,if (x==0) 2.1+0.45*z else 0.15-0.4*z*x,-1.45*z]],
    metersPerUnit:1.0,upAxis:'Y'})^;

let title = "Canopy studio";
tools.page(roof,"canopy",title,nav.breadcrumbs(title))^
