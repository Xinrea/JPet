// Run with node --test tests/panel_sse_test.mjs. No WebView or native app required.
import assert from "node:assert/strict";
import test from "node:test";

test("panel events resume after disconnects without replaying old navigation", async t => {
  const sources = [];
  globalThis.document = new EventTarget();
  globalThis.fetch = async () => new Response();
  globalThis.EventSource = class {
    static CLOSED = 2;
    constructor(url) {
      assert.equal(url, "/api/sse");
      sources.push(this);
    }
    close() { this.readyState = 2; }
  };
  t.mock.timers.enable({ apis: ["setTimeout"] });
  const { sse } = await import("../resources/panel/src/sse.js");
  const events = [];
  const unsubscribe = sse.subscribe(({ data }) => events.push(data));
  const first = sources[0];
  first.onopen();
  first.onmessage({ data: "OPEN_TASKS" });
  const late = [];
  sse.subscribe(({ data }) => late.push(data));
  assert.deepEqual(late, []);

  first.readyState = 0; // Browser is already reconnecting.
  first.onerror();
  t.mock.timers.tick(10000);
  assert.equal(first.readyState, 0);
  assert.equal(sources.length, 1);
  first.onopen();
  assert.deepEqual(events, ["OPEN_TASKS", "RESYNC"]);
  unsubscribe();

  first.readyState = EventSource.CLOSED;
  first.onerror();
  t.mock.timers.tick(5000);
  assert.equal(sources.length, 2);
  sources[1].onopen();
  document.hidden = true;
  document.dispatchEvent(new Event("visibilitychange"));
  assert.deepEqual(late, ["RESYNC", "RESYNC"]);
  document.hidden = false;
  document.dispatchEvent(new Event("visibilitychange"));
  assert.deepEqual(late, ["RESYNC", "RESYNC", "RESYNC"]);
  assert.deepEqual(events, ["OPEN_TASKS", "RESYNC"]);
  sse.close();
  assert.equal(sources[1].readyState, EventSource.CLOSED);
});
