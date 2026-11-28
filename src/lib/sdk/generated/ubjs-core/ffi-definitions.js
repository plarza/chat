// Tag factories for the `DEFINITIONS` table. Players read `.tag`, plus `.name`
// for Callback/Struct and `.inner` for Reference/MutReference; `.inner`
// mirrors the napi parser (`runtimes/napi/src/register/spec_from_js.rs`).
export const FfiType = {
    UInt8: { tag: "UInt8" },
    Int8: { tag: "Int8" },
    UInt16: { tag: "UInt16" },
    Int16: { tag: "Int16" },
    UInt32: { tag: "UInt32" },
    Int32: { tag: "Int32" },
    UInt64: { tag: "UInt64" },
    Int64: { tag: "Int64" },
    Float32: { tag: "Float32" },
    Float64: { tag: "Float64" },
    Handle: { tag: "Handle" },
    RustBuffer: { tag: "RustBuffer" },
    ForeignBytes: { tag: "ForeignBytes" },
    RustCallStatus: { tag: "RustCallStatus" },
    VoidPointer: { tag: "VoidPointer" },
    Void: { tag: "Void" },
    Callback: (name) => ({ tag: "Callback", name }),
    Struct: (name) => ({ tag: "Struct", name }),
    Reference: (inner) => ({ tag: "Reference", inner }),
    MutReference: (inner) => ({ tag: "MutReference", inner }),
};
/** One table for a library of several namespaces, so one player and one port
 * serve them all. Function names are crate-prefixed, and each foreign trait's
 * callbacks and structs carry its namespace, so only uniffi's generic shapes
 * share a name across namespaces. A shared name whose definitions differ
 * throws; that takes two names that concatenate alike, such as namespace `app`
 * with trait `CoreListener` and namespace `app_core` with trait `Listener`.
 * Definitions are compared as JSON, so as the bindgen writes them. */
export function uniffiMergeDefinitions(tables) {
    if (tables.length === 0) {
        throw new Error("uniffiMergeDefinitions: no tables to merge");
    }
    const merge = (key) => {
        // No prototype, so `constructor` and friends are names like any other.
        const out = Object.create(null);
        for (const table of tables) {
            for (const [name, def] of Object.entries(table[key])) {
                if (name in out && JSON.stringify(out[name]) !== JSON.stringify(def)) {
                    throw new Error(`uniffiMergeDefinitions: ${key} ${name} differs between namespaces`);
                }
                out[name] = def;
            }
        }
        return out;
    };
    return {
        // One library has one allocator: any namespace's buffer functions serve all.
        symbols: tables[0].symbols,
        functions: merge("functions"),
        callbacks: merge("callbacks"),
        structs: merge("structs"),
    };
}
//# sourceMappingURL=ffi-definitions.js.map