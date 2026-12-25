<script>
  import { onDestroy } from "svelte";
  import { Button } from "flowbite-svelte";
  import PhotoIcon from "../assets/photo.svg";
  import imgClothes1 from "../assets/c1.png";
  import imgClothes2 from "../assets/c2.png";
  import imgClothes3 from "../assets/c3.png";
  import { sse } from "../sse.js";

  export let current = 0;
  const clothesImages = [imgClothes1, imgClothes2, imgClothes3];
  const mouths = Array.from({ length: 6 }, (_, i) => `ParamMouth${i + 1}`);
  /** @type {{name: string, options: [label: string, param: string, value?: boolean][]}[]} */
  const groups = [
    { name: "发型", options: [["长发", "ParamHair", true], ["短发", "ParamHair", false]] },
    { name: "头饰", options: [["左耳", "ParamLEars"], ["右耳", "ParamREars"], ["贝雷帽", "ParamHat"]] },
    { name: "眼部", options: [["圈圈眼", "ParamDizzy"], ["星星眼", "ParamEyeStar"], ["眼镜", "ParamGlasses"]] },
    { name: "脸颊", options: [["流汗", "ParamSweat"], ["脸黑", "ParamBlackFace"], ["脸红", "ParamRedFace"]] },
    { name: "嘴型", options: mouths.map((param, i) => [`嘴型 ${i + 1}`, param, true]) },
    { name: "下身", options: [["腿饰", "ParamLegs"], ["鞋子", "ParamShoes"], ["尾巴", "ParamTail"]] },
    { name: "其它", options: [["枪", "ParamGun"]] },
  ];

  let parts = null;
  let saving = false;
  let loadError = false;
  let saveError = "";
  let requestVersion = 0;
  let refreshPending = false;

  async function updatePartStatus() {
    if (document.hidden) return;
    if (saving) { refreshPending = true; return; }
    const version = ++requestVersion;
    try {
      const response = await fetch("/api/parts", { cache: "no-store" });
      if (!response.ok) throw new Error();
      const data = await response.json();
      if (version !== requestVersion) return;
      parts = data;
      loadError = false;
    } catch {
      if (version === requestVersion) loadError = true;
    }
  }

  // Hair and mouth options select a value; the other parts toggle independently.
  async function selectPart(param, enable = !parts[param]) {
    if (saving || parts[param] === enable) return;
    saving = true;
    saveError = "";
    ++requestVersion;
    try {
      const response = await fetch("/api/parts", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ param, enable }),
      });
      if (!response.ok) throw new Error();
      if (mouths.includes(param)) {
        for (const mouth of mouths) parts[mouth] = mouth === param;
      } else {
        parts[param] = enable;
      }
    } catch {
      saveError = "装扮未能应用，请重试。";
    } finally {
      saving = false;
      if (refreshPending) { refreshPending = false; updatePartStatus(); }
    }
  }

  let takingPhoto = false;
  let photoError = false;
  async function snapshot() {
    takingPhoto = true;
    photoError = false;
    try {
      const response = await fetch("/api/snapshot", { method: "POST" });
      photoError = !response.ok;
    } catch {
      photoError = true;
    } finally {
      takingPhoto = false;
    }
  }

  updatePartStatus();
  const unsubscribe = sse.subscribe((event) => {
    if (event.data === "SETTINGS_UPDATE" || event.data === "RESYNC") updatePartStatus();
  });
  onDestroy(unsubscribe);
</script>

<div class="dress-layout">
  <div class="dress-preview game-card">
    <span>当前衣装</span>
    <img src={clothesImages[current]} alt="轴伊的当前衣装" />
    <strong>轴伊 Joi</strong>
    <p>装扮效果请在桌面查看</p>
  </div>
  <div class="dress-grid">
    {#if loadError}
      <p class="feedback error" role="alert">装扮加载失败。<button class="underline" on:click={updatePartStatus}>重新加载</button></p>
    {:else if !parts}
      <p role="status">正在读取装扮…</p>
    {:else}
      {#if saveError}<p class="feedback error" role="alert">{saveError}</p>{/if}
      {#each groups as group}
        <section class="dress-card game-card" aria-label={group.name}>
          <h2>{group.name}</h2>
          <div class="dress-options">
            {#each group.options as [label, param, value]}
              {#if param !== "ParamHat" || current === 1}
                <button aria-pressed={!!parts[param] === (value ?? true)} disabled={saving}
                  on:click={() => selectPart(param, value)}>{label}</button>
              {/if}
            {/each}
          </div>
        </section>
      {/each}
    {/if}
  </div>
</div>
<div class="dress-photo">
  <Button on:click={snapshot} disabled={takingPhoto || saving}><img src={PhotoIcon} height="20" width="20" alt="" /><span class="ml-2">拍张照</span></Button>
  {#if photoError}<p class="feedback error" role="alert">拍照请求失败，请重试。</p>
  {:else}<span>保存一张当前角色的 PNG 截图</span>{/if}
</div>

<style>
  .dress-layout { display: grid; grid-template-columns: 185px minmax(0, 1fr); gap: 18px; align-items: start; }
  .dress-preview { position: sticky; top: 0; display: flex; flex-direction: column; align-items: center; padding: 20px 10px; background: repeating-linear-gradient(135deg, #ffffff55 0 12px, transparent 12px 24px), linear-gradient(#f4fae8, #fff); }
  .dress-preview > span { font-size: 11px; font-weight: 800; letter-spacing: 2px; color: var(--green-ink); }
  .dress-preview > img { width: 115px; height: auto; margin: 18px 0; filter: drop-shadow(0 5px 2px #adc79122); }
  .dress-preview strong { font-size: 14px; font-weight: 900; color: var(--ink); }
  .dress-preview p { font-size: 11px; color: var(--muted); margin-top: 8px; }
  .dress-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 16px; }
  .dress-grid > p { grid-column: 1 / -1; }
  .dress-card { padding: 16px; min-width: 0; }
  .dress-card h2 { font-size: 13px; font-weight: 900; margin-bottom: 13px; padding-left: 9px; border-left: 3px solid #b7d986; }
  .dress-options { display: grid; grid-template-columns: repeat(3, minmax(0, 1fr)); gap: 7px; }
  .dress-options button { padding: 7px 0; border: 1px solid var(--line); border-radius: 7px; background: #fafbf7; color: var(--ink); font-size: 12px; font-weight: 700; }
  .dress-options button:hover { border-color: #aecd89; }
  .dress-options button[aria-pressed="true"] { background: #eff8e1; color: var(--green-ink); border-color: #8ab95b; box-shadow: inset 0 0 0 1px #aecd89; }
  .dress-photo { display: flex; flex-direction: column; align-items: center; gap: 12px; margin: 26px 0 8px; }
  .dress-photo > span { font-size: 11px; color: var(--muted); }
  @media (max-width: 680px) { .dress-layout { grid-template-columns: minmax(0, 1fr); } .dress-preview { position: relative; } .dress-preview > img { height: 165px; width: auto; } }
  @media (max-width: 460px) { .dress-grid { grid-template-columns: minmax(0, 1fr); gap: 12px; } }
</style>
