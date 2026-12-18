// JSPI builds (-sJSPI --js-library=lazyfs-jspi-lib.js): fd_read/fd_pread become suspending
// imports. Reads of lazy game files (lazyfs.js, jspi mode) return a promise and suspend the wasm
// stack until the File read settles; every other read, a lazy one whose blocks are all cached included, returns a
// number, which does not suspend (__async: true, as 'auto' would wrap every return value in a promise). Only reads: V8 throws
// SuspendError on any call of a suspending import outside boxedwine_tick (event handlers log
// through fd_write), even one that returns no promise.
addToLibrary({
  // A lazy read: 0 with the count at pnum, or a promise of that when lazyReadvAsync has to wait for a read.
  $lazyReadv: (stream, iov, iovcnt, offset, pnum) => {
    var fail = (e) => { vnboxReport('lazyfs', 'read of ' + stream.path + ' failed: ' + e); return {{{ cDefs.EIO }}}; };
    var done = (num) => { {{{ makeSetValue('pnum', 0, 'num', SIZE_TYPE) }}}; return 0; };
    try {
      var r = lazyReadvAsync(stream, iov, iovcnt, offset);
    } catch (e) {
      return fail(e);
    }
    return typeof r === 'number' ? done(r) : r.then(done, fail);
  },
  fd_read__postset: 'globalThis.boxedwineJspiReads = true;', // lazyfs.js picks jspi mode when this global exists
  fd_read__deps: ['$doReadv', '$lazyReadv'],
  fd_read__async: true,
  fd_read: (fd, iov, iovcnt, pnum) => {
    try {
      var stream = SYSCALLS.getStreamFromFD(fd);
      if (stream.node.lazyAsync) return lazyReadv(stream, iov, iovcnt, undefined, pnum);
      var num = doReadv(stream, iov, iovcnt);
      {{{ makeSetValue('pnum', 0, 'num', SIZE_TYPE) }}};
      return 0;
    } catch (e) { // a library replacement gets no catch from libwasi.js (wrapSyscallFunction)
      if (e.name !== 'ErrnoError') throw e;
      return e.errno;
    }
  },
  fd_pread__deps: ['$doReadv', '$lazyReadv'],
  fd_pread__i53abi: true,
  fd_pread__async: true,
  fd_pread: (fd, iov, iovcnt, offset, pnum) => {
    if (isNaN(offset)) return {{{ cDefs.EFBIG }}};
    var stream = SYSCALLS.getStreamFromFD(fd);
    if (stream.node.lazyAsync) return lazyReadv(stream, iov, iovcnt, offset, pnum);
    var num = doReadv(stream, iov, iovcnt, offset);
    {{{ makeSetValue('pnum', 0, 'num', SIZE_TYPE) }}};
    return 0;
  },
});
