export type FfiTypeDesc = {
    tag: "UInt8";
} | {
    tag: "Int8";
} | {
    tag: "UInt16";
} | {
    tag: "Int16";
} | {
    tag: "UInt32";
} | {
    tag: "Int32";
} | {
    tag: "UInt64";
} | {
    tag: "Int64";
} | {
    tag: "Float32";
} | {
    tag: "Float64";
} | {
    tag: "Handle";
} | {
    tag: "RustBuffer";
} | {
    tag: "ForeignBytes";
} | {
    tag: "RustCallStatus";
} | {
    tag: "VoidPointer";
} | {
    tag: "Void";
} | {
    tag: "Callback";
    name: string;
} | {
    tag: "Struct";
    name: string;
} | {
    tag: "Reference";
    inner: FfiTypeDesc;
} | {
    tag: "MutReference";
    inner: FfiTypeDesc;
};
export declare const FfiType: {
    UInt8: {
        readonly tag: "UInt8";
    };
    Int8: {
        readonly tag: "Int8";
    };
    UInt16: {
        readonly tag: "UInt16";
    };
    Int16: {
        readonly tag: "Int16";
    };
    UInt32: {
        readonly tag: "UInt32";
    };
    Int32: {
        readonly tag: "Int32";
    };
    UInt64: {
        readonly tag: "UInt64";
    };
    Int64: {
        readonly tag: "Int64";
    };
    Float32: {
        readonly tag: "Float32";
    };
    Float64: {
        readonly tag: "Float64";
    };
    Handle: {
        readonly tag: "Handle";
    };
    RustBuffer: {
        readonly tag: "RustBuffer";
    };
    ForeignBytes: {
        readonly tag: "ForeignBytes";
    };
    RustCallStatus: {
        readonly tag: "RustCallStatus";
    };
    VoidPointer: {
        readonly tag: "VoidPointer";
    };
    Void: {
        readonly tag: "Void";
    };
    Callback: (name: string) => {
        readonly tag: "Callback";
        readonly name: string;
    };
    Struct: (name: string) => {
        readonly tag: "Struct";
        readonly name: string;
    };
    Reference: (inner: FfiTypeDesc) => {
        readonly tag: "Reference";
        readonly inner: FfiTypeDesc;
    };
    MutReference: (inner: FfiTypeDesc) => {
        readonly tag: "MutReference";
        readonly inner: FfiTypeDesc;
    };
};
/** One field of a `#[repr(C)]` struct, in declaration order. */
export interface FieldDesc {
    name: string;
    type: FfiTypeDesc;
}
/** Present on a future-starting export when the player runs the poll loop
 * itself. The registered entry then takes `(...args, status, signal)` and
 * returns a Promise of the completed value, whose FFI type is `ret`. */
export interface AsyncFunctionDef {
    poll: string;
    cancel: string;
    complete: string;
    free: string;
    ret: FfiTypeDesc;
}
/** One FFI export. `hasRustCallStatus` adds a trailing status pointer. */
export interface FunctionDef {
    args: FfiTypeDesc[];
    ret: FfiTypeDesc;
    hasRustCallStatus: boolean;
    async?: AsyncFunctionDef;
}
/** One function Rust calls into JavaScript. `outReturn` means the C
 * signature returns through a trailing out-pointer rather than by value. */
export interface CallbackDef {
    args: FfiTypeDesc[];
    ret: FfiTypeDesc;
    hasRustCallStatus: boolean;
    outReturn?: boolean;
}
/** The table the bindgen emits as `DEFINITIONS`; every player consumes it. */
export interface ModuleDefinitions {
    symbols: {
        rustbuffer_alloc: string;
        rustbuffer_free: string;
        rustbuffer_from_bytes: string;
    };
    functions: Record<string, FunctionDef>;
    callbacks: Record<string, CallbackDef>;
    structs: Record<string, FieldDesc[]>;
}
/** One table for a library of several namespaces, so one player and one port
 * serve them all. Function names are crate-prefixed, and each foreign trait's
 * callbacks and structs carry its namespace, so only uniffi's generic shapes
 * share a name across namespaces. A shared name whose definitions differ
 * throws; that takes two names that concatenate alike, such as namespace `app`
 * with trait `CoreListener` and namespace `app_core` with trait `Listener`.
 * Definitions are compared as JSON, so as the bindgen writes them. */
export declare function uniffiMergeDefinitions(tables: readonly ModuleDefinitions[]): ModuleDefinitions;
//# sourceMappingURL=ffi-definitions.d.ts.map