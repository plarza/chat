import { type UniffiByteArray } from "./ffi-types.ts";
export declare const CALL_SUCCESS = 0;
export declare const CALL_ERROR = 1;
export declare const CALL_UNEXPECTED_ERROR = 2;
export declare const CALL_CANCELLED = 3;
type StringLifter = (bytes: UniffiByteArray) => string;
export type UniffiRustCallStatus = {
    code: number;
    errorBuf?: UniffiByteArray;
};
/**
 * Drop the result of a call nothing is waiting on.
 *
 * A player over a port answers even a void call with a promise; a closed
 * channel rejects it, and nothing else would hear it.
 */
export declare function uniffiIgnoreVoidResult(result: unknown, what: string, onFulfilled?: (value: any) => void): void;
export declare class UniffiRustCaller<Status extends UniffiRustCallStatus> {
    private statusConstructor;
    constructor(statusConstructor: () => Status);
    rustCall<T>(caller: RustCallFn<Status, T>, liftString?: StringLifter): T;
    rustCallWithError<T>(errorHandler: UniffiErrorHandler, caller: RustCallFn<Status, T>, liftString?: StringLifter): T;
    createCallStatus(): Status;
    createErrorStatus(code: number, errorBuf: UniffiByteArray): Status;
    makeRustCall<T>(caller: RustCallFn<Status, T>, liftString: StringLifter, errorHandler?: UniffiErrorHandler): T;
    rustCallAsync<T>(caller: AsyncRustCallFn<Status, T>, liftString?: StringLifter): Promise<T>;
    rustCallWithErrorAsync<T>(errorHandler: UniffiErrorHandler, caller: AsyncRustCallFn<Status, T>, liftString?: StringLifter): Promise<T>;
    makeRustCallAsync<T>(caller: AsyncRustCallFn<Status, T>, liftString: StringLifter, errorHandler?: UniffiErrorHandler): Promise<T>;
}
export type UniffiErrorHandler = (buffer: UniffiByteArray) => Error;
type RustCallFn<S, T> = (status: S) => T;
type AsyncRustCallFn<S, T> = (status: S) => T | Promise<T>;
/**
 * A member of any object, acting as a GC guard / destructor guard.
 *
 * The object has a destructor lambda, called when the GC collects the object.
 */
export type UniffiGcObject = {
    /**
     * Called by the `object.uniffiDestroy()` to disable the
     * action of the destructor guard.
     */
    markDestroyed(): void;
};
export {};
//# sourceMappingURL=rust-call.d.ts.map