/* tslint:disable */
/* eslint-disable */

export class Client {
    private constructor();
    free(): void;
    [Symbol.dispose](): void;
    /**
     * Any request of the screens', its argument and answer as JSON.
     */
    call(method: string, arg: string): Promise<string>;
    /**
     * Stops everything and lets go of the store (another worker takes over).
     */
    close(): void;
    deviceId(): string;
    homeserver(): string;
    /**
     * The same as C reads it: text in UTF-8, numbers in 64 bits (ios/core/rows.h).
     */
    listRaw(method: string, arg: string): Promise<Uint8Array>;
    /**
     * A request whose answer is a list: rows, as an update has them.
     */
    list(method: string, arg: string): Promise<Uint8Array>;
    /**
     * Signs out: tells the server, and deletes this account's stores.
     */
    logout(prefix: string): Promise<void>;
    /**
     * Media bytes: a thumbnail (with `width`/`height`) or the whole file. Answers
     * `[bytes, mimetype]`.
     */
    media(source: string, width?: number | null, height?: number | null, animated?: boolean | null, reload?: boolean | null): Promise<Array<any>>;
    /**
     * Opens an account and starts syncing. `origin`: the page's own address.
     */
    static open(prefix: string, key: Uint8Array | number[], origin: string): Promise<Client>;
    /**
     * A picture small, if it is on the device.
     */
    preview(source: string): Promise<Uint8Array | undefined>;
    /**
     * Sends a file (`args` as `OutgoingAttachment` without its bytes).
     */
    sendAttachment(args: string, data: Uint8Array | number[], thumbnail?: Uint8Array | number[] | null): Promise<void>;
    /**
     * Uploads bytes to the media repository: the `mxc://` URI.
     */
    uploadMedia(data: Uint8Array | number[], mimetype: string): Promise<string>;
    userId(): string;
    /**
     * Wakes sync: the network came back, or the machine woke.
     */
    wake(): void;
    /**
     * Watches a topic (`live`).
     */
    watch(topic: string): Feed;
}

/**
 * Something watched.
 */
export class Feed {
    private constructor();
    free(): void;
    [Symbol.dispose](): void;
    /**
     * Whoever waits for the next update hears that there is none.
     */
    end(): void;
    /**
     * The next update, once there is one. Undefined once the account is closed.
     */
    next(raw?: boolean | null): Promise<any>;
}

/**
 * A machine-readable representation of the authenticity for a `ShieldState`.
 */
export enum ShieldStateCode {
    /**
     * Not enough information available to check the authenticity.
     */
    AuthenticityNotGuaranteed = 0,
    /**
     * The sending device isn't yet known by the Client.
     */
    UnknownDevice = 1,
    /**
     * The sending device hasn't been verified by the sender.
     */
    UnsignedDevice = 2,
    /**
     * The sender hasn't been verified by the Client's user.
     */
    UnverifiedIdentity = 3,
    /**
     * The sender was previously verified but changed their identity.
     */
    VerificationViolation = 4,
    /**
     * The `sender` field on the event does not match the owner of the device
     * that established the Megolm session.
     */
    MismatchedSender = 5,
}

export function abortOAuth(): void;

/**
 * A blur of a small copy of a picture, to send with it.
 */
export function blurhash(rgba: Uint8Array | number[], width: number, height: number): string | undefined;

/**
 * Deletes an account's stores (its own and the crypto store).
 */
export function deleteStores(prefix: string): Promise<void>;

/**
 * Finds a server and how to sign in there.
 */
export function discover(server: string): Promise<string>;

export function finishOAuth(callback: string): Promise<void>;

/**
 * Whether a sign-in finished and waits for its store.
 */
export function hasNewSession(): boolean;

export function loginPassword(username: string, password: string, device_name: string): Promise<void>;

/**
 * The account's user id, of the sign-in waiting for its store.
 */
export function newSessionUser(): string | undefined;

/**
 * The first thing the worker does with the engine.
 */
export function start(): void;

export function startOAuth(redirect_uri: string, client_uri: string, client_name: string, logo_uri?: string | null): Promise<string>;

export type InitInput = RequestInfo | URL | Response | BufferSource | WebAssembly.Module;

export interface InitOutput {
    readonly memory: WebAssembly.Memory;
    readonly __wbg_client_free: (a: number, b: number) => void;
    readonly __wbg_feed_free: (a: number, b: number) => void;
    readonly abortOAuth: () => void;
    readonly blurhash: (a: number, b: number, c: number, d: number) => [number, number];
    readonly client_call: (a: number, b: number, c: number, d: number, e: number) => any;
    readonly client_close: (a: number) => void;
    readonly client_deviceId: (a: number) => [number, number];
    readonly client_homeserver: (a: number) => [number, number];
    readonly client_list: (a: number, b: number, c: number, d: number, e: number) => any;
    readonly client_listRaw: (a: number, b: number, c: number, d: number, e: number) => any;
    readonly client_logout: (a: number, b: number, c: number) => any;
    readonly client_media: (a: number, b: number, c: number, d: number, e: number, f: number, g: number) => any;
    readonly client_open: (a: number, b: number, c: number, d: number, e: number, f: number) => any;
    readonly client_preview: (a: number, b: number, c: number) => any;
    readonly client_sendAttachment: (a: number, b: number, c: number, d: number, e: number, f: number, g: number) => any;
    readonly client_uploadMedia: (a: number, b: number, c: number, d: number, e: number) => any;
    readonly client_userId: (a: number) => [number, number];
    readonly client_wake: (a: number) => void;
    readonly client_watch: (a: number, b: number, c: number) => [number, number, number];
    readonly deleteStores: (a: number, b: number) => any;
    readonly discover: (a: number, b: number) => any;
    readonly feed_end: (a: number) => void;
    readonly feed_next: (a: number, b: number) => any;
    readonly finishOAuth: (a: number, b: number) => any;
    readonly hasNewSession: () => number;
    readonly loginPassword: (a: number, b: number, c: number, d: number, e: number, f: number) => any;
    readonly newSessionUser: () => [number, number];
    readonly start: () => void;
    readonly startOAuth: (a: number, b: number, c: number, d: number, e: number, f: number, g: number, h: number) => any;
    readonly rust_sqlite_wasm_host_sleep: (a: bigint, b: number) => void;
    readonly rust_sqlite_wasm_host_random: (a: number, b: number) => number;
    readonly rust_sqlite_wasm_host_epoch_timestamp_in_ms: (a: number) => number;
    readonly rust_sqlite_wasm_abort: () => void;
    readonly rust_sqlite_wasm_assert_fail: (a: number, b: number, c: number, d: number) => void;
    readonly rust_sqlite_wasm_calloc: (a: number, b: number) => number;
    readonly rust_sqlite_wasm_malloc: (a: number) => number;
    readonly rust_sqlite_wasm_free: (a: number) => void;
    readonly rust_sqlite_wasm_getentropy: (a: number, b: number) => number;
    readonly rust_sqlite_wasm_host_fill_entropy: (a: number, b: number) => number;
    readonly rust_sqlite_wasm_host_localtime: (a: bigint, b: number) => number;
    readonly rust_sqlite_wasm_localtime: (a: number) => number;
    readonly rust_sqlite_wasm_realloc: (a: number, b: number) => number;
    readonly sqlite3_os_end: () => number;
    readonly sqlite3_os_init: () => number;
    readonly rust_zstd_wasm_shim_calloc: (a: number, b: number) => number;
    readonly rust_zstd_wasm_shim_free: (a: number) => void;
    readonly rust_zstd_wasm_shim_malloc: (a: number) => number;
    readonly rust_zstd_wasm_shim_memcmp: (a: number, b: number, c: number) => number;
    readonly rust_zstd_wasm_shim_memcpy: (a: number, b: number, c: number) => number;
    readonly rust_zstd_wasm_shim_memmove: (a: number, b: number, c: number) => number;
    readonly rust_zstd_wasm_shim_memset: (a: number, b: number, c: number) => number;
    readonly rust_zstd_wasm_shim_qsort: (a: number, b: number, c: number, d: number) => void;
    readonly wasm_bindgen_c399b674afdd54f0___convert__closures_____invoke___f64__f64______true_: (a: number, b: number, c: number, d: number) => void;
    readonly wasm_bindgen_c399b674afdd54f0___convert__closures_____invoke___js_sys_d49361d8f5e023b9___Function_fn_wasm_bindgen_c399b674afdd54f0___JsValue_____wasm_bindgen_c399b674afdd54f0___sys__Undefined___js_sys_d49361d8f5e023b9___Function_fn_wasm_bindgen_c399b674afdd54f0___JsValue_____wasm_bindgen_c399b674afdd54f0___sys__Undefined_______true_: (a: number, b: number, c: any, d: any) => void;
    readonly wasm_bindgen_c399b674afdd54f0___convert__closures_____invoke___wasm_bindgen_c399b674afdd54f0___JsValue__core_6a51abefd5362b2___result__Result_____wasm_bindgen_c399b674afdd54f0___JsError___true_: (a: number, b: number, c: any) => [number, number];
    readonly wasm_bindgen_c399b674afdd54f0___convert__closures_____invoke___wasm_bindgen_c399b674afdd54f0___JsValue__core_6a51abefd5362b2___result__Result_____wasm_bindgen_c399b674afdd54f0___JsError___true__31: (a: number, b: number, c: any) => [number, number];
    readonly wasm_bindgen_c399b674afdd54f0___convert__closures_____invoke___web_sys_63753bb7589d3176___features__gen_Event__Event______true_: (a: number, b: number, c: any) => void;
    readonly wasm_bindgen_c399b674afdd54f0___convert__closures_____invoke_______true_: (a: number, b: number) => void;
    readonly __wbindgen_malloc: (a: number, b: number) => number;
    readonly __wbindgen_realloc: (a: number, b: number, c: number, d: number) => number;
    readonly __wbindgen_free: (a: number, b: number, c: number) => void;
    readonly __wbindgen_exn_store: (a: number) => void;
    readonly __externref_table_alloc: () => number;
    readonly __wbindgen_externrefs: WebAssembly.Table;
    readonly __wbindgen_destroy_closure: (a: number, b: number) => void;
    readonly __externref_table_dealloc: (a: number) => void;
    readonly __wbindgen_start: () => void;
}

export type SyncInitInput = BufferSource | WebAssembly.Module;

/**
 * Instantiates the given `module`, which can either be bytes or
 * a precompiled `WebAssembly.Module`.
 *
 * @param {{ module: SyncInitInput }} module - Passing `SyncInitInput` directly is deprecated.
 *
 * @returns {InitOutput}
 */
export function initSync(module: { module: SyncInitInput } | SyncInitInput): InitOutput;

/**
 * If `module_or_path` is {RequestInfo} or {URL}, makes a request and
 * for everything else, calls `WebAssembly.instantiate` directly.
 *
 * @param {{ module_or_path: InitInput | Promise<InitInput> }} module_or_path - Passing `InitInput` directly is deprecated.
 *
 * @returns {Promise<InitOutput>}
 */
export default function __wbg_init (module_or_path: { module_or_path: InitInput | Promise<InitInput> } | InitInput | Promise<InitInput>): Promise<InitOutput>;
