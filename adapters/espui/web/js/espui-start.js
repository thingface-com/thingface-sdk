/* SPDX-License-Identifier: Apache-2.0
 * Copyright 2026 START BIT SISTEMAS LTDA
 *
 * ThingFace adapter for ESPUI (F2 T16.2): starts the ESPUI front when the page loads. ESPUI's index.htm does it with
 * <body onload="javascript:start();">, an inline handler the cloud's CSP refuses (script-src takes the bundle's files
 * and the hashes of its inline <script> blocks, never an attribute): this file does the same from the bundle. */
window.addEventListener("load", function () {
  start();
});
