// SPDX-License-Identifier: MIT
//
// Test-only: publish the raw wasm export of wink_smoke_main. The page wraps
// it in WebAssembly.promising, which accepts a wasm function and not the JS
// wrapper Module._wink_smoke_main is -- exactly what an embedder like the
// .NET runtime does for its own exports.
var LibraryWinkTest = {
  wink_test_publish__postset:
    "addOnPostRun(function () {" +
    "  var exports = typeof wasmExports != 'undefined' ? wasmExports : Module['asm'];" +
    "  Module['winkSmokeRaw'] = exports['wink_smoke_main'];" +
    "});",
  wink_test_publish: function () {},

  // A fresh task, so no JS frame sits between promising and the wasm body.
  wink_test_run_promising__deps: ['$UTF8ToString'],
  wink_test_run_promising: function (namePtr) {
    var name = UTF8ToString(namePtr);
    var exports = typeof wasmExports != 'undefined' ? wasmExports : Module['asm'];
    var run = WebAssembly.promising(exports[name]);
    setTimeout(function () {
      run()['catch'](function (e) { err('wink test: ' + name + ' failed: ' + (e && e.stack || e)); });
    }, 0);
  },

  // WebGPU errors nobody captured so far (library_wink.js counts them): a
  // validation error fails no GL call, so a test that provokes one looks
  // for it here.
  wink_test_webgpu_errors__deps: ['$WINK'],
  wink_test_webgpu_errors: function () {
    return WINK.errors | 0;
  },

  // How the page's query asks to lose the device, as enum loss in
  // wink_smoke.c: not at all, ?loss=read or ?loss=map.
  wink_test_loss: function () {
    var loss = new URLSearchParams(location.search).get('loss');
    return [null, 'read', 'map'].indexOf(loss);
  },

  // Lose the device the driver uses, as a crashed GPU process would.
  wink_test_lose_device__deps: ['$WINK'],
  wink_test_lose_device__postset:
    "var winkTestDevice, winkTestMaps = 0, winkTestAdopt = WINK.adopt;" +
    "WINK.adopt = function (device) { winkTestDevice = device; return winkTestAdopt(device); };",
  wink_test_lose_device: function () {
    winkTestDevice['destroy']();
  },

  // Count the buffer maps from here on, and lose the device while the first
  // of them is pending if asked to.
  wink_test_watch_maps__deps: ['wink_test_lose_device'],
  wink_test_watch_maps: function (lose) {
    var buffer = globalThis['GPUBuffer'].prototype, map = buffer['mapAsync'];
    buffer['mapAsync'] = function () {
      var pending = map.apply(this, arguments);
      if (!winkTestMaps++ && lose) winkTestDevice['destroy']();
      return pending;
    };
  },
  wink_test_maps__deps: ['wink_test_lose_device'],
  wink_test_maps: function () {
    return winkTestMaps;
  },
};
mergeInto(LibraryManager.library, LibraryWinkTest);
