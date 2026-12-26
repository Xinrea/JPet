// Run with node --test tests/panel_json_action_test.mjs.
import assert from "node:assert/strict";
import test from "node:test";
import { requestJsonAction } from "../resources/panel/src/requestJsonAction.js";

test("JSON actions forward request options and return the parsed state", async t => {
  const state = { queue: [{ id: 2 }] };
  const fetch = t.mock.method(globalThis, "fetch", async () => Response.json(state));
  const url = "/api/task/queue/2/move";
  const options = { method: "POST", headers: { "Content-Type": "application/json" }, body: '{"direction":-1}' };
  assert.deepEqual(await requestJsonAction(url, options, "任务操作失败，请重试。"), state);
  assert.deepEqual(fetch.mock.calls[0].arguments, [url, options]);
});

test("HTTP errors prefer the server message and fall back to the page message", async t => {
  let error = "经验不足";
  t.mock.method(globalThis, "fetch", async () => Response.json({ error }, { status: 400 }));
  const action = () => requestJsonAction("/api/attr/speed", { method: "POST" }, "操作失败，请重试");
  await assert.rejects(action(), { message: "经验不足" });
  error = "";
  await assert.rejects(action(), { message: "操作失败，请重试" });
});

test("invalid JSON surfaces the parse error even on HTTP failure", async t => {
  t.mock.method(globalThis, "fetch", async () => new Response("not JSON", { status: 500 }));
  await assert.rejects(requestJsonAction("/api/attr/speed", { method: "DELETE" }, "操作失败，请重试"), SyntaxError);
});
