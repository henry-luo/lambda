import busy: ._thread_close_worker

// S13.1.3v2: closing the window while a document's thread worker computes
// waits for the worker's current call, joins it, and exits cleanly.
view <app> () any^ state st:{started:false} {
    <main
        <button id:"go", type:"button", "Start">
        <p id:"status", if (st.started) "started" else "waiting">>
}
on click(evt) {
    let worker = start(busy.spin, [2000], {mode: 'thread', owner: 'document'}) ^ {null}
    st = {started: worker != null}
    return 'handled'
}
<html <body apply(<app>)>>
