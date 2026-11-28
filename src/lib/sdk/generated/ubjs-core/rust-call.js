/*
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/
 */
import { UniffiInternalError } from "./errors.js";
export const CALL_SUCCESS = 0;
export const CALL_ERROR = 1;
export const CALL_UNEXPECTED_ERROR = 2;
export const CALL_CANCELLED = 3;
const emptyStringLifter = (bytes) => "An error occurred decoding a string";
/**
 * Drop the result of a call nothing is waiting on.
 *
 * A player over a port answers even a void call with a promise; a closed
 * channel rejects it, and nothing else would hear it.
 */
export function uniffiIgnoreVoidResult(result, what, onFulfilled) {
    if (result && typeof result.then === "function") {
        result.then(onFulfilled, (e) => {
            // A closed channel rejects every queued free; the page already knows it is gone.
            if (e?.name === "ChannelClosedError") {
                return;
            }
            console.error(`${what} failed`, e);
        });
    }
}
export class UniffiRustCaller {
    statusConstructor;
    constructor(statusConstructor) {
        this.statusConstructor = statusConstructor;
    }
    rustCall(caller, liftString = emptyStringLifter) {
        return this.makeRustCall(caller, liftString);
    }
    rustCallWithError(errorHandler, caller, liftString = emptyStringLifter) {
        return this.makeRustCall(caller, liftString, errorHandler);
    }
    createCallStatus() {
        return this.statusConstructor();
    }
    createErrorStatus(code, errorBuf) {
        const status = this.statusConstructor();
        status.code = code;
        status.errorBuf = errorBuf;
        return status;
    }
    makeRustCall(caller, liftString, errorHandler) {
        const callStatus = this.statusConstructor();
        let returnedVal = caller(callStatus);
        uniffiCheckCallStatus(callStatus, liftString, errorHandler);
        return returnedVal;
    }
    // The async twins exist for players that answer over a message port: the
    // status object is filled in when the reply lands, so it is checked after
    // the caller's promise resolves rather than after it returns.
    rustCallAsync(caller, liftString = emptyStringLifter) {
        return this.makeRustCallAsync(caller, liftString);
    }
    rustCallWithErrorAsync(errorHandler, caller, liftString = emptyStringLifter) {
        return this.makeRustCallAsync(caller, liftString, errorHandler);
    }
    async makeRustCallAsync(caller, liftString, errorHandler) {
        const callStatus = this.statusConstructor();
        const returnedVal = await caller(callStatus);
        uniffiCheckCallStatus(callStatus, liftString, errorHandler);
        return returnedVal;
    }
}
function uniffiCreateCallStatus() {
    return { code: CALL_SUCCESS };
}
function uniffiCheckCallStatus(callStatus, liftString, errorHandler) {
    switch (callStatus.code) {
        case CALL_SUCCESS:
            return;
        case CALL_ERROR: {
            const errorBuf = callStatus.errorBuf;
            if (errorBuf) {
                if (errorHandler) {
                    throw errorHandler(errorBuf);
                }
            }
            throw new UniffiInternalError.UnexpectedRustCallError();
        }
        case CALL_UNEXPECTED_ERROR: {
            // When the rust code sees a panic, it tries to construct a RustBuffer
            // with the message.  But if that code panics, then it just sends back
            // an empty buffer.
            const errorBuf = callStatus.errorBuf;
            if (errorBuf) {
                if (errorBuf.byteLength > 0) {
                    throw new UniffiInternalError.RustPanic(liftString(errorBuf));
                }
            }
            throw new UniffiInternalError.RustPanic("Rust panic");
        }
        case CALL_CANCELLED:
            // #RUST_TASK_CANCELLATION:
            //
            // This error code is expected when a Rust Future is cancelled or aborted, either
            // from the foreign side, or from within Rust itself.
            //
            // As of uniffi-rs v0.28.0, call cancellation is only checked for in the Swift bindings,
            // and uses an Unimplemeneted error.
            throw new UniffiInternalError.AbortError();
        default:
            throw new UniffiInternalError.UnexpectedRustCallStatusCode();
    }
}
//# sourceMappingURL=rust-call.js.map