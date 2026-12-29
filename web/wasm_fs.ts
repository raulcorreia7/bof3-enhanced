// Emscripten library for wasm32. A single fread may span several iovecs.
// Suspend once per syscall so no seek position advances during stack unwind.
declare function addToLibrary(library: object): void;
declare const HEAPU32: Uint32Array;
declare const HEAPU8: Uint8Array;
declare const Asyncify: {
  handleAsync(run: () => Promise<number>): number;
  currData: number | null;
  whenDone(): Promise<number>;
};
interface WasmStream {
  position: number;
  node: { bof3Read?: (offset: number, length: number) => Promise<Uint8Array> };
}
declare const FS: { getStream(fd: number): WasmStream | undefined };
declare function doReadv(stream: WasmStream, iov: number, count: number): number;
declare const Module: { bof3Streaming?: () => Promise<number> | undefined };

function installStreaming() {
  Module["bof3Streaming"] = () => Asyncify.currData ? Asyncify.whenDone() : undefined;
}

addToLibrary({
  fd_read__deps: ["$FS", "$doReadv", "$Asyncify"],
  fd_read__async: true,
  fd_read__postset: `(${installStreaming.toString()})();`,
  fd_read: function (fd: number, iov: number, count: number, result: number) {
    const stream = FS.getStream(fd);
    if (!stream) return 8; // WASI EBADF
    const read = stream.node.bof3Read;
    if (!read) {
      try {
        HEAPU32[result >>> 2] = doReadv(stream, iov, count);
        return 0;
      } catch (error) {
        if (error && typeof error === "object" && "errno" in error) return Number(error.errno);
        throw error;
      }
    }
    return Asyncify.handleAsync(async () => {
      let total = 0;
      try {
        for (let i = 0; i < count; ++i) {
          const index = (iov >>> 2) + 2 * i;
          const size = HEAPU32[index + 1];
          const bytes = await read(stream.position + total, size);
          HEAPU8.set(bytes, HEAPU32[index]);
          total += bytes.length;
          if (bytes.length < size) break;
        }
        stream.position += total;
        HEAPU32[result >>> 2] = total;
        return 0;
      } catch {
        return 29; // WASI EIO
      }
    });
  },
});
