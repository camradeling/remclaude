.pragma library

// Shared helpers for showing a profile's connection state.

function stateOf(states, id) {
    for (var i = 0; i < states.length; ++i)
        if (states[i].id === id) return states[i]
    return { id: id, opened: false, connected: false, busy: false, awaiting: false, unread: 0, error: "" }
}

// red: last request failed; amber: Claude working / reply owed;
// green: connected; dim red: opened but down; grey: never opened.
function dotColor(st) {
    if (st.error)                 return "#c05050"
    if (st.busy || st.awaiting)   return "#d0a040"
    if (st.connected)             return "#7abf7a"
    if (st.opened)                return "#8a5050"
    return "#55556a"
}

function describe(st) {
    if (st.error)     return "error: " + st.error
    if (st.busy)      return "Claude is working…"
    if (st.awaiting)  return "waiting for a reply"
    if (st.connected) return "connected"
    if (st.opened)    return "disconnected"
    return "not opened yet"
}
