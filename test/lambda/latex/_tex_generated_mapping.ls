import snapshot: ._tex_native_snapshot

// Compare full public trees with the separately captured retired engine.
pub fn check(entries) any^ {
 let checked=[for(entry in entries) {
  let actual=parse(entry.source,{type:"latex"}) ^ {null};
  {source:entry.source,match:actual!=null and snapshot.tree_matches(actual,entry,entry.source)^}
 }];
 {cases:len(checked),failures:[for(result in checked where not result.match) result]}
}

// Compare the emitted text and complete trees in their native math context.
pub fn check_context(entries, messages) any^ {
 let checked=[for(entry in entries) {
  let text=parse(entry.source,{type:"tex"}) ^ {null};
  let tree=parse(entry.source,{type:"latex"}) ^ {null};
  {source:entry.source,tex:text!=null and text.text==entry.tex.text and text.messages==messages and
      text.diagnostics==entry.tex.diagnostics and text.packages==entry.tex.packages,
   tree:tree!=null and snapshot.tree_matches(tree,entry,entry.source)^}
 }];
 {cases:len(checked),failures:[for(result in checked where not result.tex or not result.tree) result]}
}
