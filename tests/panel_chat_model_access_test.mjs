// Run with node --test tests/panel_chat_model_access_test.mjs.
import assert from "node:assert/strict";
import test from "node:test";
import { chatModelAccess } from "../resources/panel/src/chatModelAccess.js";

test("only OpenRouter lists models without a key", () => {
  assert.equal(chatModelAccess("", "", "typed", {}, "").canListModels, false);
  assert.equal(chatModelAccess("openrouter", "", "", {}, "").canListModels, true);
  assert.equal(chatModelAccess("deepseek", "", " ", { thirdparty: true }, "").canListModels, false);
  assert.equal(chatModelAccess("deepseek", "", "typed", {}, "").canListModels, true);
  assert.deepEqual(chatModelAccess("deepseek", "", "", { deepseek: true }, "https://example.org/v1"),
    { endpointChanged: false, chatHasKey: true, canListModels: true });
});

test("a saved third-party key only applies to the exact saved endpoint after trimming input", () => {
  const saved = "https://example.org/v1";
  const access = (url, key = "") => chatModelAccess("thirdparty", url, key, { thirdparty: true }, saved);
  assert.deepEqual(access(` ${saved} `), { endpointChanged: false, chatHasKey: true, canListModels: true });
  assert.deepEqual(access(`${saved}/`, " "), { endpointChanged: true, chatHasKey: false, canListModels: false });
  assert.deepEqual(access(`${saved}/`, "typed"), { endpointChanged: true, chatHasKey: false, canListModels: true });
  assert.equal(access(" ", "typed").canListModels, false);
  assert.equal(chatModelAccess("thirdparty", saved, "", {}, saved).canListModels, false);
});
