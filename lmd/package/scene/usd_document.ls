// Keep the analytic editor for a standalone patch. Composed assets use the model viewer.
import docs: .document
import editor: .nurbs_editor
import nurbs: .nurbs
import assets: .asset
import paths: lambda.io.path
import u: .usd_layer

pub fn render_document_file(source,options=null) element^ {
    let doc=input(source,'auto')^
    let layer=if (u.tag(doc)=='usdPackage' and len(u.kids(doc))==1) u.kids(doc)[0] else doc
    let roots=[for (n in u.kids(layer)^ where name(n)^=='spec') n]
    let analytic=if (len(roots)==1 and contains(["NurbsPatch","NurbsCurves"],roots[0].schema)^)
        (nurbs.read(source,'auto') ^ { null })
    if (analytic!=null) editor.page(analytic,source++".edited",paths.basename(source)^)^
    else docs.render_asset(source,assets.load(source,{id:"model",cage:true,preview:true})^,"USD")^
}
