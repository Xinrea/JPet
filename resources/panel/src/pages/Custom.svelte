<script>
  import {
    ButtonGroup,
    RadioButton,
    Button,
    CheckboxButton,
  } from "flowbite-svelte";
  import PhotoIcon from "../assets/photo.svg";
  import imgClothes1 from "../assets/c1.png";
  import imgClothes2 from "../assets/c2.png";
  import imgClothes3 from "../assets/c3.png";
  import { onDestroy } from "svelte";
  import { sse } from "../sse.js";
  const clothesImages = [imgClothes1, imgClothes2, imgClothes3];

  export let current = 0;

  let parts_status = {};
  const mouths = [1, 2, 3, 4, 5, 6].map(i => `ParamMouth${i}`);
  let hair, mouth, saved, error = "", saving = false, refreshPending = false;
  let readVersion = 0;

  function applyParts(data) {
    saved = data;
    parts_status = { ...data };
    hair = data.ParamHair ? "long" : "short";
    mouth = mouths.find(key => data[key]) || "";
  }

  function snapshot() {
    fetch("/api/snapshot", {
      method: "POST",
    });
  }

  async function updatePartStatus() {
    if (document.hidden) return;
    if (saving) { refreshPending = true; return; }
    const version = ++readVersion;
    try {
      const response = await fetch("/api/parts", { cache: "no-store" });
      if (!response.ok) throw new Error();
      const data = await response.json();
      if (version === readVersion) { applyParts(data); error = ""; }
    } catch {
      if (version === readVersion) error = "无法读取装扮设置";
    }
  }

  async function savePart(param, enable) {
    ++readVersion;
    saving = true;
    error = "";
    try {
      const response = await fetch("/api/parts", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ param, enable }),
      });
      if (!response.ok) throw new Error();
      if (mouths.includes(param)) {
        for (const key of mouths) saved[key] = key === param;
      } else saved[param] = enable;
    } catch {
      applyParts(saved);
      error = "装扮保存失败，请重试";
    } finally {
      saving = false;
      if (refreshPending) { refreshPending = false; updatePartStatus(); }
    }
  }

  updatePartStatus();
  const unsubscribe = sse.subscribe((event) => {
    if (event.data === "SETTINGS_UPDATE" || event.data === "RESYNC") updatePartStatus();
  });
  onDestroy(unsubscribe);
</script>

{#if error}<p class="feedback error" role="alert">{error} <button class="underline" on:click={updatePartStatus}>重新加载</button></p>{/if}
<div class="dress-layout">
  <div class="dress-preview game-card"><img src={clothesImages[current]} alt="轴伊的当前衣装" /><strong>轴伊 Joi</strong></div>
  <fieldset class="dress-grid" disabled={!saved || saving} aria-label="装扮"><section class="dress-card game-card"><h2>发型</h2>
<ButtonGroup>
  <RadioButton name="hair" bind:group={hair} value="long" on:change={() => savePart("ParamHair", true)}>长发</RadioButton>
  <RadioButton name="hair" bind:group={hair} value="short" on:change={() => savePart("ParamHair", false)}>短发</RadioButton>
</ButtonGroup>
</section>
<section class="dress-card game-card"><h2>头饰</h2>
<ButtonGroup>
  <CheckboxButton bind:checked={parts_status.ParamLEars} on:change={() => savePart("ParamLEars", parts_status.ParamLEars)}>左耳</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamREars} on:change={() => savePart("ParamREars", parts_status.ParamREars)}>右耳</CheckboxButton>
  {#if current == 1}
    <CheckboxButton bind:checked={parts_status.ParamHat} on:change={() => savePart("ParamHat", parts_status.ParamHat)}>贝雷帽</CheckboxButton>
  {/if}
</ButtonGroup>
</section>
<section class="dress-card game-card"><h2>眼部</h2>
<ButtonGroup>
  <CheckboxButton bind:checked={parts_status.ParamDizzy} on:change={() => savePart("ParamDizzy", parts_status.ParamDizzy)}>圈圈眼</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamEyeStar} on:change={() => savePart("ParamEyeStar", parts_status.ParamEyeStar)}>星星眼</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamGlasses} on:change={() => savePart("ParamGlasses", parts_status.ParamGlasses)}>眼镜</CheckboxButton>
</ButtonGroup>
</section>
<section class="dress-card game-card"><h2>脸颊</h2>
<ButtonGroup>
  <CheckboxButton bind:checked={parts_status.ParamSweat} on:change={() => savePart("ParamSweat", parts_status.ParamSweat)}>流汗</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamBlackFace} on:change={() => savePart("ParamBlackFace", parts_status.ParamBlackFace)}>脸黑</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamRedFace} on:change={() => savePart("ParamRedFace", parts_status.ParamRedFace)}>脸红</CheckboxButton>
</ButtonGroup>
</section>
<section class="dress-card game-card"><h2>嘴型</h2>
<ButtonGroup>
  {#each mouths as param, i}
    <RadioButton name="mouth" bind:group={mouth} value={param} on:change={() => savePart(param, true)}>嘴{i + 1}</RadioButton>
  {/each}
</ButtonGroup>
</section>
<section class="dress-card game-card"><h2>下身</h2>
<ButtonGroup>
  <CheckboxButton bind:checked={parts_status.ParamLegs} on:change={() => savePart("ParamLegs", parts_status.ParamLegs)}>腿饰</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamShoes} on:change={() => savePart("ParamShoes", parts_status.ParamShoes)}>鞋子</CheckboxButton>
  <CheckboxButton bind:checked={parts_status.ParamTail} on:change={() => savePart("ParamTail", parts_status.ParamTail)}>尾巴</CheckboxButton>
</ButtonGroup>
</section>
<section class="dress-card game-card"><h2>其它</h2>
<ButtonGroup>
  <CheckboxButton bind:checked={parts_status.ParamGun} on:change={() => savePart("ParamGun", parts_status.ParamGun)}>枪</CheckboxButton>
</ButtonGroup>

</section></fieldset>
</div>
<div class="dress-photo"><Button on:click={snapshot}><img src={PhotoIcon} height="20" width="20" alt="" /><span class="ml-2">拍张照</span></Button><span>保存一张当前角色的 PNG 截图</span></div>
<style>
  .dress-layout { display: grid; grid-template-columns: 185px minmax(0, 1fr); gap: 18px; align-items: start; }
  .dress-preview { position: sticky; top: 0; display: flex; flex-direction: column; align-items: center; padding: 20px 10px; background: repeating-linear-gradient(135deg, #ffffff55 0 12px, transparent 12px 24px), linear-gradient(#f4fae8, #fff); }
  .dress-preview > img { width: 115px; height: auto; margin-bottom: 18px; filter: drop-shadow(0 5px 2px #adc79122); }
  .dress-preview strong { font-size: 14px; font-weight: 900; color: var(--ink); }
  .dress-grid { display: grid; min-width: 0; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 16px; }
  .dress-card { padding: 16px; min-width: 0; }
  .dress-card h2 { font-size: 13px; font-weight: 900; margin-bottom: 13px; padding-left: 9px; border-left: 3px solid #b7d986; }
  .dress-card :global(div.inline-flex) { display: flex; flex-wrap: wrap; gap: 8px; }
  .dress-card :global(label) { border-radius: 7px !important; margin: 0 !important; padding: 7px 11px; font-size: 12px; }
  .dress-card :global(label.text-primary-700) { background: #eff8e1; color: #619332; border-color: #aecd89; box-shadow: inset 0 0 0 1px #d8e8c0; }
  .dress-card :global(label:has(input:focus-visible)) { outline: 3px solid #84bb49; outline-offset: 3px; }
  .dress-photo { display: flex; flex-direction: column; align-items: center; gap: 12px; margin: 26px 0 8px; }
  .dress-photo > span { font-size: 10px; color: var(--muted); }
  @media (max-width: 680px) { .dress-layout { grid-template-columns: minmax(0, 1fr); } .dress-preview { position: relative; } .dress-preview > img { height: 165px; width: auto; } }
  @media (max-width: 460px) { .dress-grid { grid-template-columns: minmax(0, 1fr); gap: 12px; } }
</style>
