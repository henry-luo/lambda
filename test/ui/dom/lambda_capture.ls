import dom

// The event store must call interpreted Lambda procedures during capture (D8.3.1).
pn capture_scroll(evt) {
    let owner = dom.get_element_by_id(dom.root_node(evt.target),"capture-owner")
    dom.set_attribute(owner,"data-captured","yes")
}
view <document> { ~.rendered }
on load(evt) {
    let owner = dom.get_element_by_id(evt.target,"capture-owner")
    owner.add_event_listener("scroll",capture_scroll,true)^
    return 'handled'
}
<html apply(<document rendered:<body
    <main id:"capture-owner",'data-captured':"no",<div id:"capture-child","Child">>>>)>
