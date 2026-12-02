import dom
import navigation: ~~._navigation
import rigid: .rigid_module
import control: ._control

view <rigid_controls> { ~.rendered }
on click(evt) {
    let button = dom.closest(evt.target, "button")
    if (button == null) { return 'pass' }
    let operation = dom.get_attribute(button, "id")
    if ((not contains(["play", "pause", "step", "reset"], operation))^) { return 'pass' }
    let document = dom.root_node(evt.target)
    let world = dom.get_element_by_id(document, "world")
    let result = control.operate(world, if (operation == "step") {operation:operation,ticks:1} else {operation:operation})^
    dom.set_text_content(dom.get_element_by_id(document, "status"), operation ++ (if (result.tick == null) "" else " — tick " ++ string(result.tick)))
    return 'handled'
}

<html
    <head <link rel:"stylesheet",href:"../demo.css"><title "Lambda physics"><style "body { margin: 24px; background: #171c25; color: #edf2f8; font-family: sans-serif; } scene { display: block; }">>
    apply(<rigid_controls rendered:<body
        navigation.breadcrumbs("Basic rigid bodies", "../index.html");
        <h1 "Native rigid-body physics">
        <p "Three boxes fall onto the floor. Physics advances at 120 ticks per second.">
        <p <button id:"play", "Play"> " " <button id:"pause", "Pause"> " "
            <button id:"step", "Step"> " " <button id:"reset", "Reset">>
        <p id:"status", "Playing">
        rigid.scene>>)
>
