pn calculate(parent, p) {
    let a = receive()^
    send(parent, {tag: p.tag, value: a + p.bias})^
    let b = receive()^
    return {values: p.samples * b, tag: p.tag}
}
pn blocked() { return receive()^ }
pn fail_worker() { raise error("worker failed") }
pn main() {
    let job = start(calculate, [self(), {tag: "oak", bias: 2, samples: [1.25, 2.5]}], {mode: 'thread'})^
    let pending = start(blocked, [], {mode: 'thread'})^
    send(job, 40)^
    let reply = receive()^
    let early: any | error = wait(pending, timeout: 5)
    send(job, 2)^
    let first = select(job, pending)^
    let result = wait(first)^
    cancel(pending)
    let stopped: any | error = wait(pending)
    let failure = start(fail_worker, [], {mode: 'thread'})^
    let err: any | error = wait(failure)
    print(format([reply.tag, reply.value, first == job, result.values, result.tag,
        early.code, stopped.code, err.message], {type:'json', compact:true})^)
}
