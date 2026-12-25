<script>
  import "./app.css";
  import Profile from "./pages/Profile.svelte";
  import Task from "./pages/Task.svelte";
  import Document from "./pages/Document.svelte";
  import Setting from "./pages/Setting.svelte";
  import Custom from "./pages/Custom.svelte";
  import Achievement from "./pages/Achievement.svelte";
  import Conversation from "./pages/Conversation.svelte";
  import AchievementIcon from "./components/AchievementIcon.svelte";
  import { onDestroy } from "svelte";
  import UiIcon from "./components/UiIcon.svelte";
  import fanAvatar from "./assets/fan.png";
  import { sse } from "./sse.js";
  import { reportFrontendError } from "./logger.js";

  let activeTab = 0;
  let contentViewport;
  let chatDraft = "";
  const tabs = [
    { id: "profile", name: "总览", icon: "home" },
    { id: "chat", name: "对话", icon: "chat" },
    { id: "task", name: "任务", icon: "task" },
    { id: "achievement", name: "成就", icon: "trophy" },
    { id: "custom", name: "装扮", icon: "dress" },
    { id: "setting", name: "设置", icon: "settings" },
    { id: "document", name: "说明", icon: "book" },
  ];
  const tabIndex = (id) => tabs.findIndex((item) => item.id === id);
  function selectTab(index) {
    activeTab = index;
    if (contentViewport) contentViewport.scrollTop = 0;
  }

  let receivedAt = performance.now();
  let profileRequest = 0;
  let game = null;
  let profileError = false;

  // fetch current status
  function updateProfile() {
    if (document.hidden) return;
    const request = ++profileRequest;
    fetch("/api/profile", { cache: "no-store" })
      .then((res) => {
        if (!res.ok) {
          throw new Error(`profile request failed: HTTP ${res.status}`);
        }
        return res.json();
      })
      .then((data) => {
        if (request !== profileRequest) return;
        if (!data.attributes || !data.clothes || !Array.isArray(data.buffs)) {
          throw new Error("Invalid profile response");
        }
        profileError = false;
        receivedAt = performance.now();
        game = data;
      })
      .catch((error) => {
        if (request !== profileRequest) return;
        profileError = true;
        reportFrontendError("[App] profile request failed", error);
      });
  }

  let updater = {};
  let need_update = false;
  $: need_update = updater.need_update === true;
  let versionTimer;
  let versionRequest = 0;
  let destroyed = false;
  function fetchVersionInfo() {
    clearTimeout(versionTimer);
    if (document.hidden) return;
    const request = ++versionRequest;
    return fetch("/api/version")
      .then((res) => res.json())
      .then((d) => {
        if (request === versionRequest) updater = d;
      })
      .catch((error) => reportFrontendError("[App] version status failed", error))
      .finally(() => {
        if (!destroyed && request === versionRequest) versionTimer = setTimeout(fetchVersionInfo,
          ["checking", "downloading", "verifying", "installing"].includes(updater.state) ? 1000 : 30000);
      });
  }

  updateProfile();

  fetchVersionInfo();

  let achievementNotice = [];
  let noticeTimer;
  const unsubscribe = sse.subscribe((e) => {
    if (e.data === "OPEN_TASKS") selectTab(tabIndex("task"));
    if (e.data === "UPDATE" || e.data === "RESYNC") updateProfile();
    if (e.data === "RESYNC") fetchVersionInfo();
    if (e.data === "SOFTWARE_UPDATE") {
      selectTab(tabIndex("document"));
      fetchVersionInfo();
    }
    if (e.data.startsWith("{")) {
      try {
        const message = JSON.parse(e.data);
        if (message.type === "ACHIEVEMENT_UNLOCKED") {
          achievementNotice = message.achievements;
          clearTimeout(noticeTimer);
          noticeTimer = setTimeout(() => achievementNotice = [], 7000);
        }
      } catch (error) { reportFrontendError("[App] invalid achievement event", error); }
    }
  });
  onDestroy(() => { destroyed = true; unsubscribe(); sse.close(); clearTimeout(noticeTimer); clearTimeout(versionTimer); });
</script>

<main class="jpet-panel">
  <header class="panel-header">
    <div class="panel-brand"><img src={fanAvatar} alt="" /><strong>JPet</strong></div>
    <div class="header-resources" aria-label="成长数据">
      <span class="resource-chip"><span class="exp-symbol">EXP</span><strong>{game?.attributes.exp.toLocaleString() ?? "—"}</strong></span>
      <span class="resource-chip star-chip"><UiIcon name="star" size={16} /><span class="sr-only">星级</span><strong>{game?.starcnt ?? "—"}</strong></span>
    </div>
  </header>
  <nav class="panel-tabs panel-scroll" aria-label="功能页面">
    {#each tabs as tab, index}
      <button class:active={activeTab === index} aria-current={activeTab === index ? "page" : undefined} on:click={() => selectTab(index)}>
        <UiIcon name={tab.icon} size={20} /><span>{tab.name}</span>
        {#if tab.id === "document" && need_update}<span class="update-dot" aria-label="有新版本"></span>{/if}
      </button>
    {/each}
  </nav>
  <!-- svelte-ignore a11y-no-noninteractive-tabindex -->
  <div bind:this={contentViewport} class="panel-content panel-scroll" role="region" aria-label={tabs[activeTab].name + "内容"} tabindex="0">
    <div class="panel-inner">
      <h1 class="sr-only">{tabs[activeTab].name}</h1>
      {#if activeTab === tabIndex("profile")}
        {#if profileError}
          <p class="feedback error mb-4" role="alert">成长数据加载失败。<button class="underline" on:click={updateProfile}>重新加载</button></p>
        {/if}
        {#if game}
          <Profile attributes={game.attributes} expdiff={game.expdiff} clothes={game.clothes}
            buffs={game.buffs} starcnt={game.starcnt} attrLimit={game.attr_limit}
            expProgress={game.exp_progress_seconds} buycost={game.buycost}
            revertgain={game.revertgain} starAvailable={game.star_available} {receivedAt} on:refresh={updateProfile} />
        {:else if !profileError}
          <p class="feedback" role="status">正在读取成长数据…</p>
        {/if}
      {:else if activeTab === tabIndex("task")}
        <Task attributes={game?.attributes} on:refresh={updateProfile} />
      {:else if activeTab === tabIndex("achievement")}
        <Achievement />
      {:else if activeTab === tabIndex("custom")}
        <Custom current={game?.clothes.current} />
      {:else if activeTab === tabIndex("chat")}
        <Conversation bind:draft={chatDraft} />
      {/if}
      <div class="page-view" class:hide={activeTab !== tabIndex("setting")}><Setting active={activeTab === tabIndex("setting")} /></div>
      <div class="page-view document-view" class:hide={activeTab !== tabIndex("document")}><Document bind:updater on:refresh={fetchVersionInfo} /></div>
    </div>
  </div>
  {#if achievementNotice.length > 0}
    <div class="achievement-notice" role="status" aria-live="polite">
      <button class="notice-content" on:click={() => { selectTab(tabIndex("achievement")); achievementNotice = []; }}>
        <strong><AchievementIcon name="trophy" size={18} /> 解锁新成就</strong>
        <span><AchievementIcon name={achievementNotice[0].icon} size={16} /> {achievementNotice[0].title}{achievementNotice.length > 1 ? ` 等 ${achievementNotice.length} 项` : ""}</span>
        <small>点击查看成就收藏</small>
      </button>
      <button class="notice-dismiss" aria-label="关闭成就提示" on:click={() => achievementNotice = []}><AchievementIcon name="close" size={18} /></button>
    </div>
  {/if}
</main>

<style>
  main { display: flex; flex-direction: column; height: 100%; min-width: 0; overflow: hidden; }
  .panel-header { position: relative; display: flex; align-items: center; justify-content: space-between; gap: 12px; padding: 18px 26px; flex-shrink: 0; color: white; background: radial-gradient(circle at 75% -40%, #c1f15b77 0 32%, transparent 32.3%), repeating-linear-gradient(125deg, transparent 0 12px, #ffffff08 12px 14px), linear-gradient(110deg, #79c91b, #66b91b); border-bottom: 3px solid #ffffff9c; }
  .panel-header::before { content: ""; position: absolute; inset: 0; pointer-events: none; background-image: radial-gradient(#ffffff24 1.5px, transparent 1.5px); background-size: 10px 10px; mask-image: linear-gradient(90deg, black, transparent 32%); }
  .panel-brand { display: flex; align-items: center; gap: 12px; z-index: 1; }
  .panel-brand img { height: 46px; width: 46px; border-radius: 14px; border: 3px solid white; object-fit: cover; box-shadow: 0 3px 0 #458a1966; }
  .panel-brand strong { display: block; font-size: 24px; font-weight: 900; line-height: 1.2; letter-spacing: -.6px; text-shadow: 0 2px 0 #438b1955; }
  .header-resources { display: flex; align-items: center; gap: 8px; z-index: 1; }
  .resource-chip { display: flex; align-items: center; gap: 8px; min-height: 30px; padding: 3px 11px 3px 5px; color: var(--ink); background: #fff; border-radius: 20px; border: 1px solid #fff; box-shadow: 0 2px 0 #438b1944; font-size: 12px; font-variant-numeric: tabular-nums; }
  .exp-symbol { padding: 4px 7px; color: #663707; background: #ffcb73; border-radius: 14px; font-size: 10px; font-weight: 900; font-style: italic; }
  .star-chip { padding-left: 9px; color: #925d0d; }
  .panel-tabs { display: flex; flex-shrink: 0; gap: 4px; padding: 10px 22px; overflow-x: auto; background: #fff; border-bottom: 1px solid var(--line); z-index: 2; }
  .panel-tabs button { position: relative; display: flex; flex: 1 0 auto; align-items: center; justify-content: center; gap: 7px; min-height: 42px; padding: 9px 12px; border: 1px solid transparent; border-radius: 9px; color: #83746b; font-size: 13px; font-weight: 800; white-space: nowrap; transition: background .15s, color .15s; }
  .panel-tabs button:not(.active):hover { color: var(--green-ink); background: var(--green-soft); }
  .panel-tabs button.active { color: var(--on-green); border-color: #65b417; background: var(--green-gradient); box-shadow: inset 0 1px 0 #ffffff66, 0 3px 0 #519e19; }
  .update-dot { width: 7px; height: 7px; background: #ed7291; border: 1px solid white; border-radius: 50%; position: absolute; right: 6px; top: 6px; }
  /* Pages with sticky bottom bars read --content-pad-bottom to sit flush with the viewport edge. */
  .panel-content { --content-pad-bottom: 16px; position: relative; flex: 1; min-height: 0; overflow: auto; scrollbar-gutter: stable; padding: 24px 26px var(--content-pad-bottom); }
  .panel-content:focus-visible { outline: 2px solid var(--green); outline-offset: -2px; }
  .panel-inner { width: 100%; max-width: 980px; margin: 0 auto; }
  .page-view { min-width: 0; }
  .hide { display: none; }
  .achievement-notice { position: fixed; bottom: 24px; right: 24px; z-index: 50; display: flex; max-width: calc(100vw - 48px); border: 2px solid #d4e8bc; border-radius: 14px; background: #fff; box-shadow: 0 5px 0 #e1eacd, 0 10px 35px #55643b26; color: var(--green-ink); }
  .notice-content { display: flex; flex-direction: column; gap: 5px; padding: 16px 20px; text-align: left; font-size: 13px; }
  .notice-content small { font-size: 11px; }
  .notice-content strong, .notice-content span { display: flex; align-items: center; gap: 6px; }
  .notice-dismiss { align-self: flex-start; padding: 12px; }
  @media (max-width: 660px) {
    .panel-tabs { padding: 7px 8px 9px; gap: 3px; }
    .panel-tabs button { flex: 1 1 0; flex-direction: column; gap: 2px; padding: 4px 0; font-size: 12px; }
    .update-dot { right: 3px; top: 3px; }
  }
  @media (max-width: 560px) {
    .panel-header { padding: 14px 16px; }
    .panel-tabs button :global(svg) { width: 17px; height: 17px; }
    .panel-content { --content-pad-bottom: 14px; padding: 20px 14px var(--content-pad-bottom); }
    .panel-brand { gap: 8px; }
    .header-resources { gap: 5px; }
    .resource-chip { padding-right: 8px; gap: 4px; font-size: 11px; }
  }
  @media (max-width: 460px) {
    .panel-header { padding: 12px; gap: 6px; }
    .panel-brand img { height: 36px; width: 36px; flex-shrink: 0; }
    .panel-brand strong { font-size: 20px; }
  }
  @media (max-height: 620px) {
    .panel-header { padding-block: 8px; }
    .panel-brand img { width: 34px; height: 34px; }
    .panel-content { padding-top: 12px; }
  }
</style>
