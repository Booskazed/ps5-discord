// SPDX-License-Identifier: GPL-3.0-or-later
// Captures Webpack require (Hermes) or Haul loader in NPXS40003 (Control Center)
// without touching nexHEN globals (__nexhenRequire / __nexhenCapturing).
(function (g) {
  function say(text) {
    g.__dcordCapture = text;
    try {
      if (g.console && g.console.log) g.console.log("[dcord] capture: " + text);
      else if (typeof g.nativeLoggingHook === "function")
        g.nativeLoggingHook("[dcord] capture: " + text, 1);
    } catch (e) {}
  }

  var hermes = typeof g.HermesInternal !== "undefined";
  if (g.__dcordRequire || g.__dcordCapturing) {
    say("skipped (" + (g.__dcordRequire ? "already held" : "in progress") + ")");
    return;
  }

  var proto = g.Function && g.Function.prototype;
  var original = proto && proto.call;
  if (typeof original !== "function") {
    say("impossible: Function.prototype.call is " + typeof original);
    return;
  }

  var limit = 6000;
  var calls = 0;

  function release(reason) {
    g.__dcordCapturing = false;
    if (proto.call === hook) proto.call = original;
    say(reason + " after " + calls + " call(s)");
  }

  function hook() {
    calls++;
    if (!hermes && typeof g.__haul_application !== "undefined") {
      release("haul detected");
      return original.apply(this, arguments);
    }
    if (arguments.length === 4) {
      var mod = arguments[1];
      var exp = arguments[2];
      var req = arguments[3];
      if (typeof req === "function" && mod && typeof mod === "object" &&
          mod.exports === exp && req.c && req.m) {
        g.__dcordRequire = req;
        release("captured webpack require");
      }
    }
    if (calls >= limit && g.__dcordCapturing) {
      release("gave up");
    }
    return original.apply(this, arguments);
  }

  g.__dcordCapturing = true;
  proto.call = hook;
  if (proto.call !== hook) {
    g.__dcordCapturing = false;
    say("could not hook Function.prototype.call");
  } else {
    say("armed on " + (hermes ? "Hermes" : "non-Hermes"));
  }
})(typeof globalThis !== "undefined" ? globalThis : this);
