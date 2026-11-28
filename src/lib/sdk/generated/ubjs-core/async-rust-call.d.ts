import { type UniffiByteArray } from "./ffi-types.ts";
import { type UniffiHandle } from "./handle-map.ts";
import { type UniffiErrorHandler, type UniffiRustCallStatus, UniffiRustCaller } from "./rust-call.ts";
export type UniffiRustFutureContinuationCallback = (handle: UniffiHandle, pollResult: number) => void;
type PollFunc = (rustFuture: bigint, cb: UniffiRustFutureContinuationCallback, handle: UniffiHandle) => void | Promise<void>;
export interface UniffiRustFutureFns<F, S extends UniffiRustCallStatus> {
    poll: PollFunc;
    cancel: (rustFuture: bigint) => void | Promise<void>;
    complete: (rustFuture: bigint, status: S) => F | Promise<F>;
    free: (rustFuture: bigint) => void | Promise<void>;
}
/**
 * This method calls an asynchronous method on the Rust side.
 *
 * It manages the impedence mismatch between JS promises and Rust futures.
 *
 * @param rustFutureFunc calls the Rust client side code. Uniffi machinery gives back
 *  a handle to the Rust future.
 * @param pollFunc is then called periodically. This sends a JS callback, and the RustFuture handle
 *  to Rust. In practice, this poll is implemented as a Promise, which the callback resolves.
 * @param cancelFunc is currently unexposed to client code.
 * @param completeFunc once the Rust future polls as complete, the completeFunc is called to get
 *  the result and any errors that were encountered.
 * @param freeFunc is finally called with the Rust future handle to drop the now complete Rust
 *  future.
 *
 * The poll loop runs here, behind the same call site as a player that runs it
 * itself.
 */
export declare function uniffiRustCallAsync<F, S extends UniffiRustCallStatus, T>(rustCaller: UniffiRustCaller<S>, rustFutureFunc: () => bigint | Promise<bigint>, pollFunc: PollFunc, cancelFunc: (rustFuture: bigint) => void | Promise<void>, completeFunc: (rustFuture: bigint, status: S) => F | Promise<F>, freeFunc: (rustFuture: bigint) => void | Promise<void>, liftFunc: (lower: F) => T, liftString: (bytes: UniffiByteArray) => string, asyncOpts?: {
    signal: AbortSignal;
}, errorHandler?: UniffiErrorHandler): Promise<T>;
/**
 * The call site for a player that runs the poll loop itself: one awaited
 * entry, then lift. The pre-abort check and the status-to-throw stay here.
 */
export declare function uniffiRustCallAsyncEntry<F, S extends UniffiRustCallStatus, T>(rustCaller: UniffiRustCaller<S>, entry: (status: S, signal: AbortSignal | undefined) => F | Promise<F>, liftFunc: (lower: F) => T, liftString: (bytes: UniffiByteArray) => string, asyncOpts?: {
    signal: AbortSignal;
}, errorHandler?: UniffiErrorHandler): Promise<T>;
/**
 * A player's async function as one entry, `(...args, status, signal) =>
 * Promise`: `start` takes the first `argCount` arguments and returns the
 * future, which is then driven by `uniffiDriveRustFuture`.
 *
 * `start` runs before any await, because a player's lowered arguments may
 * alias its memory until the call returns. So a throwing `start` throws out
 * of the entry rather than rejecting.
 */
export declare function uniffiAsyncEntry<F, S extends UniffiRustCallStatus>(argCount: number, start: (...args: any[]) => bigint, fns: UniffiRustFutureFns<F, S>): (...args: any[]) => Promise<F>;
/**
 * Polls an already-started future to READY, completes it into `status` and
 * frees it. Never throws on a non-zero status: the caller reads it.
 */
export declare function uniffiDriveRustFuture<F, S extends UniffiRustCallStatus>(rustFuture: bigint, fns: UniffiRustFutureFns<F, S>, status: S, signal?: AbortSignal): Promise<F>;
export declare function uniffiRustFutureHandleCount(): number;
export {};
//# sourceMappingURL=async-rust-call.d.ts.map