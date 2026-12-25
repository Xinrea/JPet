<script>
  import { onMount, onDestroy, createEventDispatcher } from "svelte";
  import { visibleInterval } from "../visibleInterval.js";
  import { Input, Button, Select } from "flowbite-svelte";
  import SettingCard from "./SettingCard.svelte";
  import UiIcon from "./UiIcon.svelte";
  import SettingToggle from "./SettingToggle.svelte";

  // Credentials are write-only; the API never returns a saved key.
  let voiceInputMode = "toggle", savedInputMode = "toggle";
  const voiceInputModes = [{ value: "toggle", name: "按一下" }, { value: "hold", name: "按住" }];
  // The voice shortcut is recorded: a KeyboardEvent.code combination such as
  // "AltRight" or "ControlLeft+Space"; "" restores the platform default.
  let voiceShortcut = "", savedShortcut = "", shortcutName = "", shortcutDefault = true;
  let recording = false, recordCodes = [], recordTimer = null;
  const modifierCode = /^(Control|Alt|Shift|Meta)(Left|Right)?$/;
  // The saved shortcut must not start voice chat while its replacement is pressed.
  const setShortcutRecording = active => fetch("/api/voice/shortcut-recording", {
    method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ active }),
  }).catch(() => {});
  function startRecording() {
    if (recording) return;
    recording = true; recordCodes = []; audioError = "";
    setShortcutRecording(true);
    window.addEventListener("keydown", recordKeyDown, true);
    window.addEventListener("keyup", recordKeyUp, true);
    window.addEventListener("blur", cancelRecording);
    recordTimer = setTimeout(cancelRecording, 15000);
  }
  function stopListening() {
    recording = false;
    clearTimeout(recordTimer);
    window.removeEventListener("keydown", recordKeyDown, true);
    window.removeEventListener("keyup", recordKeyUp, true);
    window.removeEventListener("blur", cancelRecording);
  }
  function cancelRecording() {
    if (!recording) return;
    stopListening();
    setShortcutRecording(false);
  }
  // A key other than a modifier completes the combination as it goes down (macOS
  // drops its keyup while Command is held); modifiers alone complete on release.
  function recordKeyDown(event) {
    event.preventDefault(); event.stopPropagation();
    if (event.repeat || !event.code) return;
    if (event.code === "Escape" && !recordCodes.length) { cancelRecording(); return; }
    if (!recordCodes.includes(event.code)) recordCodes = [...recordCodes, event.code];
    if (!modifierCode.test(event.code)) finishRecording();
  }
  function recordKeyUp(event) {
    event.preventDefault(); event.stopPropagation();
    if (recordCodes.length) finishRecording();
  }
  async function finishRecording() {
    if (!recording) return;
    stopListening();
    voiceShortcut = recordCodes.join("+");
    await saveAudioSettings();
    setShortcutRecording(false);
  }
  function restoreDefaultShortcut() {
    voiceShortcut = "";
    saveAudioSettings();
  }
  const openPrivacySettings = pane => fetch("/api/openlink", { method: "POST",
    body: JSON.stringify({ link: `x-apple.systempreferences:com.apple.preference.security?Privacy_${pane}` }) });
  const openInputMonitoring = () => openPrivacySettings("ListenEvent").catch(() => {});
  // Microphone and speaker; "" is the system default. A saved device that is
  // not connected stays selectable, and the default is used until it returns.
  let inputDevice = "", outputDevice = "", savedInputDevice = "", savedOutputDevice = "";
  let audioDevices = { inputs: [], outputs: [] }, devicesRefreshing = false;
  // Shortcut key, mode and devices save as soon as they change, apart from the chat settings form.
  let audioSaving = false, audioError = "";
  async function saveAudioSettings() {
    audioSaving = true; audioError = "";
    try {
      const settings = await postSettings({
        input_mode: voiceInputMode, shortcut: voiceShortcut, input_device: inputDevice, output_device: outputDevice,
      });
      if (voiceDisposed) return;
      applyAudioSettings(settings);
      audioError = settings.error || "";
      await refreshVoiceStatus();
    } catch (error) {
      if (voiceDisposed) return;
      audioError = error.message;
      voiceInputMode = savedInputMode; voiceShortcut = savedShortcut; inputDevice = savedInputDevice; outputDevice = savedOutputDevice;
    } finally {
      if (!voiceDisposed) audioSaving = false;
    }
  }
  const deviceItems = (devices, saved) => [{ value: "", name: "系统默认" },
    ...devices.map(device => ({ value: device.id, name: device.name || device.id })),
    ...(saved && !devices.some(device => device.id === saved) ? [{ value: saved, name: "已选择的设备（未连接，暂用系统默认）" }] : [])];
  $: inputItems = deviceItems(audioDevices.inputs, savedInputDevice);
  $: outputItems = deviceItems(audioDevices.outputs, savedOutputDevice);
  async function refreshDevices() {
    devicesRefreshing = true;
    try {
      const response = await fetch("/api/config/voice", { cache: "no-store" });
      const settings = await response.json();
      if (response.ok && !voiceDisposed) audioDevices = settings.audio_devices || audioDevices;
    } catch (_) { /* Keep the current list. */ } finally { devicesRefreshing = false; }
  }
  // Chat service: DeepSeek, OpenRouter or a third-party OpenAI-compatible endpoint,
  // each with its own write-only key; the model is picked from the service's list.
  let chatProviders = [], chatProvider = "", savedProvider = "", chatModel = "", chatBaseUrl = "", savedBaseUrl = "";
  let chatApiKey = "", chatKeys = {}, chatVision = false, chatContextWindow = 32768;
  let chatModels = [], modelsLoading = false, modelsError = "", modelsRequest = 0;
  let chatSaving = false, chatError = "", chatMessage = "";
  let voiceLoading = true, voiceError = "";
  let voiceStatus = null, voiceDisposed = false, voiceRefreshing = false;
  $: micPermission = voiceStatus?.microphone_permission;
  let micBusy = false;
  async function setupMicrophone() {
    micBusy = true; audioError = "";
    try {
      const response = micPermission === "denied" ? await openPrivacySettings("Microphone")
        : await fetch("/api/voice/microphone-permission", {
          method: "POST", headers: { "Content-Type": "application/json" }, body: "{}",
        });
      if (!response.ok) throw new Error();
      await refreshVoiceStatus();
    } catch (_) {
      audioError = "无法打开麦克风权限设置，请重试。";
    } finally { micBusy = false; }
  }
  // Local speech recognition (SenseVoice) and synthesis (Qwen3-TTS) models, downloaded on demand.
  let modelBusy = false, modelError = "";
  $: speechModel = voiceStatus?.speech_model;
  const megabytes = value => (Number(value || 0) / 1048576).toFixed(0);
  $: modelPercent = speechModel?.total > 0 ? Math.min(100, Math.floor(100 * speechModel.received / speechModel.total)) : 0;
  async function speechModelAction(action) {
    modelBusy = true; modelError = "";
    try {
      const response = await fetch("/api/voice/speech-model", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ action }) });
      const result = await response.json();
      if (!response.ok) throw new Error(result.error || "模型操作失败");
      await refreshVoiceStatus();
    } catch (error) { modelError = error.message; } finally { modelBusy = false; }
  }
  async function refreshVoiceStatus() {
    if (voiceDisposed || voiceRefreshing || document.hidden) return;
    voiceRefreshing = true;
    try {
      const response = await fetch("/api/voice", { cache: "no-store" });
      if (!response.ok) return;
      const status = await response.json();
      if (!voiceDisposed) voiceStatus = status;
    } catch (_) { /* The next refresh retries a temporarily unavailable panel. */ }
    finally { voiceRefreshing = false; }
  }
  function applyAudioSettings(settings) {
    voiceInputMode = savedInputMode = settings.input_mode || "toggle";
    voiceShortcut = savedShortcut = settings.shortcut || "";
    shortcutName = settings.shortcut_name || "";
    shortcutDefault = settings.shortcut_default !== false;
    inputDevice = savedInputDevice = settings.input_device || "";
    outputDevice = savedOutputDevice = settings.output_device || "";
    audioDevices = settings.audio_devices || audioDevices;
  }
  $: providerName = chatProviders.find(provider => provider.id === chatProvider)?.name || "";
  $: endpointChanged = chatProvider === "thirdparty" && chatBaseUrl.trim() !== savedBaseUrl;
  $: chatHasKey = !!chatKeys[chatProvider] && !endpointChanged;
  // OpenRouter lists models without a key; the others need a saved or typed one.
  // A function, so handlers see the values they just assigned.
  const listable = (provider, baseUrl, apiKey, keys, savedUrl) => !!provider && (provider !== "thirdparty" || !!baseUrl.trim()) &&
    (provider === "openrouter" || !!apiKey.trim() || (!!keys[provider] && (provider !== "thirdparty" || baseUrl.trim() === savedUrl)));
  $: canListModels = listable(chatProvider, chatBaseUrl, chatApiKey, chatKeys, savedBaseUrl);
  // Image input decides whether Joi can look at the desktop. The list says so
  // for DeepSeek and OpenRouter; otherwise the user ticks it.
  $: listedVision = chatModels.find(model => model.id === chatModel)?.vision;
  $: listedContextWindow = chatModels.find(model => model.id === chatModel)?.context_window;
  function changeModel() {
    // Read the just-selected model directly; reactive declarations may still refer to the old one.
    const model = chatModels.find(model => model.id === chatModel);
    chatVision = typeof model?.vision === "boolean" ? model.vision : false;
    chatContextWindow = model?.context_window ?? 32768;
  }
  // A saved model missing from the list (or before it loads) stays selectable.
  $: modelItems = [...(chatModel && !chatModels.some(model => model.id === chatModel) ? [{ value: chatModel, name: `${chatModel}（当前）` }] : []),
    ...chatModels.map(model => ({ value: model.id, name: model.name === model.id ? model.id : `${model.name} · ${model.id}` }))];
  async function loadModels() {
    if (!listable(chatProvider, chatBaseUrl, chatApiKey, chatKeys, savedBaseUrl)) return;
    const request = ++modelsRequest;
    modelsLoading = true; modelsError = "";
    const payload = { provider: chatProvider };
    if (chatProvider === "thirdparty") payload.base_url = chatBaseUrl.trim();
    if (chatApiKey.trim()) payload.api_key = chatApiKey.trim();
    try {
      const response = await fetch("/api/voice/chat-models", {
        method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(payload),
      });
      const result = await response.json();
      if (!response.ok) throw new Error(result.error || "无法获取模型列表");
      if (voiceDisposed || request !== modelsRequest) return;
      chatModels = result.models || [];
      const vision = chatModels.find(model => model.id === chatModel)?.vision;
      if (typeof vision === "boolean") chatVision = vision;
      // Refreshing metadata must not overwrite a saved or currently edited capacity.
    } catch (error) {
      if (voiceDisposed || request !== modelsRequest) return;
      chatModels = []; modelsError = error.message;
    } finally {
      if (!voiceDisposed && request === modelsRequest) modelsLoading = false;
    }
  }
  function changeProvider() {
    ++modelsRequest;
    chatModels = []; modelsError = ""; modelsLoading = false; chatApiKey = ""; chatMessage = ""; chatError = "";
    chatModel = ""; chatVision = false; chatContextWindow = 32768;
    chatBaseUrl = chatProvider === "thirdparty" ? savedBaseUrl : "";
    loadModels();
  }
  function changeBaseUrl() {
    ++modelsRequest;
    chatModels = []; modelsError = ""; modelsLoading = false;
    chatModel = ""; chatVision = false; chatApiKey = ""; chatMessage = ""; chatError = "";
    chatContextWindow = 32768;
  }
  function applyChatSettings(settings) {
    chatProviders = settings.chat_providers || chatProviders;
    chatProvider = savedProvider = settings.chat_provider || "";
    chatModel = settings.chat_model || "";
    chatVision = !!settings.chat_vision;
    chatContextWindow = settings.chat_context_window ?? 32768;
    chatBaseUrl = savedBaseUrl = settings.chat_base_url || "";
    chatKeys = settings.chat_keys || {};
  }
  function applySettings(settings) {
    applyAudioSettings(settings);
    applyChatSettings(settings);
  }
  async function loadVoiceSettings() {
    try {
      const response = await fetch("/api/config/voice", { cache: "no-store" });
      if (!response.ok) throw new Error("无法读取语音设置");
      const settings = await response.json();
      if (voiceDisposed) return;
      applySettings(settings);
      loadModels();
      await refreshVoiceStatus();
    } catch (error) {
      if (!voiceDisposed) voiceError = error.message;
    } finally {
      if (!voiceDisposed) voiceLoading = false;
    }
  }
  async function postSettings(payload) {
    const response = await fetch("/api/config/voice", {
      method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(payload),
    });
    const settings = await response.json();
    // A disk error does not undo live settings. Use the server's normalized
    // values as the baseline for the next edit while displaying the warning.
    if (settings.applied) return { ...settings.applied, error: settings.error };
    if (!response.ok) throw new Error(settings.error || "保存设置失败");
    return settings;
  }
  async function removeChatKey() {
    if (chatSaving || !savedProvider || chatProvider !== savedProvider) return;
    chatSaving = true; chatError = ""; chatMessage = "";
    ++modelsRequest;
    modelsLoading = false;
    try {
      // Removing a credential must not commit or discard pending model edits.
      const settings = await postSettings({ clear_chat_api_key: true });
      if (voiceDisposed) return;
      chatKeys = settings.chat_keys;
      chatApiKey = ""; chatModels = []; modelsError = "";
      if (settings.error) chatError = settings.error;
      else chatMessage = `${providerName} 的 API Key 已移除`;
      await refreshVoiceStatus();
    } catch (error) {
      if (!voiceDisposed) chatError = error.message;
    } finally {
      if (!voiceDisposed) chatSaving = false;
    }
  }
  async function saveChatSettings() {
    chatError = ""; chatMessage = "";
    if (endpointChanged && !chatApiKey.trim()) {
      chatError = "修改第三方接口地址后，请重新填写 API Key";
      return;
    }
    const contextWindow = Number(chatContextWindow);
    if (!Number.isInteger(contextWindow) || contextWindow < 4096 || contextWindow > 10000000) {
      chatError = "上下文窗口需为 4096 至 10000000 之间的整数（token）";
      return;
    }
    chatSaving = true;
    const payload = { chat_provider: chatProvider, chat_model: chatModel.trim(), chat_base_url: chatBaseUrl.trim(),
      chat_vision: chatVision, chat_context_window: contextWindow };
    if (chatApiKey.trim()) payload.chat_api_key = chatApiKey.trim();
    try {
      const settings = await postSettings(payload);
      if (voiceDisposed) return;
      const typedKey = !!payload.chat_api_key;
      applyChatSettings(settings);
      chatApiKey = "";
      if (settings.error) chatError = settings.error;
      else chatMessage = "大模型设置已保存";
      if (typedKey && !chatModels.length) loadModels();
      await refreshVoiceStatus();
    } catch (error) {
      if (!voiceDisposed) chatError = error.message;
    } finally {
      if (!voiceDisposed) chatSaving = false;
    }
  }
  const dispatch = createEventDispatcher();
  let historyConfirm = false, historyClearing = false, historyError = "", historyMessage = "";
  async function clearHistory() {
    historyClearing = true; historyError = ""; historyMessage = "";
    try {
      const response = await fetch("/api/voice/history", { method: "DELETE" });
      const result = await response.json().catch(() => ({}));
      dispatch("historycleared");
      if (!response.ok) throw new Error(result.error || "清空对话记录失败");
      if (!voiceDisposed) historyMessage = "对话记录已清空";
    } catch (error) {
      if (!voiceDisposed) historyError = error.message;
    } finally {
      if (!voiceDisposed) { historyClearing = false; historyConfirm = false; }
    }
  }

  onMount(() => { loadVoiceSettings(); });
  visibleInterval(refreshVoiceStatus, 800, false);
  onDestroy(() => {
    voiceDisposed = true;
    cancelRecording();
  });
</script>

<div class="voice-settings">
    <SettingCard title="语音对话" description="快捷键、声音设备与本机语音模型" icon="mic">
      <div class="voice-shortcut"><UiIcon name="mic" size={23} /><div><strong>语音快捷键</strong>
        <p><select class="mode-select" aria-label="快捷键使用方式" bind:value={voiceInputMode} on:change={saveAudioSettings} disabled={voiceLoading || audioSaving}>{#each voiceInputModes as mode}<option value={mode.value}>{mode.name}</option>{/each}</select>
          <button type="button" class="shortcut-button" class:recording aria-label="录制语音对话快捷键" title="点击后按下新的快捷键" on:click={startRecording} disabled={voiceLoading || audioSaving}>{recording ? "请按下快捷键…" : shortcutName || "…"}</button>
          {#if voiceInputMode === "hold"}打断回复并录音，松开后停止录音、播放回复。{:else}开启或关闭麦克风；开启后可连续对话，说话时可打断回复。{/if}</p>
        <p class="shortcut-help">{#if recording}按下单个键或组合键，松开即保存；Esc 取消。{:else}点击快捷键可重新录制，建议使用右侧修饰键或组合键以免误触。{#if !shortcutDefault}<button type="button" class="link-button" on:click={restoreDefaultShortcut} disabled={voiceLoading || audioSaving}>恢复默认</button>{/if}{/if}</p>
        {#if voiceStatus?.shortcut_readable === false}<p class="feedback error" role="alert">当前快捷键包含修饰键以外的按键，需要在「系统设置 → 隐私与安全性 → 输入监控」中允许 JPet 并重新打开 JPet（JPet 更新后可能需要先移除旧条目再添加）；也可以改用只含 Control、Option、Command、Shift 的快捷键。<button type="button" class="link-button" on:click={openInputMonitoring}>打开输入监控设置</button></p>{/if}</div></div>
      {#if micPermission && micPermission !== "authorized"}
        <p class="feedback" role="status">
          {#if micPermission === "not_determined"}
            <button type="button" class="link-button" on:click={setupMicrophone} disabled={micBusy}>申请麦克风权限</button>，在系统提示中点「允许」。授权不会开始录音。
          {:else if micPermission === "requesting"}
            请在 macOS 弹窗中确认是否允许 JPet 使用麦克风。
          {:else if micPermission === "denied"}
            <button type="button" class="link-button" on:click={setupMicrophone} disabled={micBusy}>打开麦克风设置</button>，在「隐私与安全性 → 麦克风」中打开 JPet 的开关。
          {:else if micPermission === "restricted"}
            麦克风访问受系统限制，请检查「屏幕使用时间」或联系管理员。
          {/if}
        </p>
      {/if}
      <div class="device-row">
        <div class="setting-field"><label for="voice-input-device">麦克风{#if micPermission === "authorized"}<span role="status">已允许</span>{/if}</label><Select id="voice-input-device" items={inputItems} bind:value={inputDevice} on:change={saveAudioSettings} placeholder="" disabled={voiceLoading || audioSaving} /></div>
        <div class="setting-field"><label for="voice-output-device">扬声器</label><Select id="voice-output-device" items={outputItems} bind:value={outputDevice} on:change={saveAudioSettings} placeholder="" disabled={voiceLoading || audioSaving} /></div>
      </div>
      <p class="setting-help">轴伊的回复从所选扬声器播放。插拔设备后可<button type="button" class="link-button" on:click={refreshDevices} disabled={devicesRefreshing}>{devicesRefreshing ? "刷新中…" : "刷新设备列表"}</button>；所选设备未连接时暂用系统默认。</p>
      {#if audioError}<p class="feedback error" role="alert">{audioError}</p>{/if}
      <div class="voice-tool">
        {#if speechModel?.state === "ready"}<strong>本机语音模型已就绪</strong><p class="setting-help">你的语音只在本机识别（SenseVoice），轴伊的声音在本机合成（Qwen3-TTS），都不会上传。模型约占 1.5 GB 磁盘，对话时约占 3 GB 内存，空闲两分钟后释放。</p>
          <Button size="xs" color="alternative" on:click={() => speechModelAction("remove")} disabled={modelBusy}>删除模型</Button>
        {:else if speechModel?.state === "downloading"}<strong>正在下载语音模型 · {modelPercent}%</strong>
          <div class="model-progress-row">
            <progress class="model-progress" value={speechModel.received || 0} max={speechModel.total || 1} aria-label="语音模型下载进度"></progress>
            <Button size="xs" color="alternative" on:click={() => speechModelAction("cancel")} disabled={modelBusy}>取消</Button>
          </div>
          <p class="setting-help">{megabytes(speechModel.received)} / {megabytes(speechModel.total)} MB</p>
        {:else}<strong>需要先下载本机语音模型</strong><p class="setting-help">语音识别与轴伊的声音合成共约 1.5 GB，下载一次即可，都在本机运行。</p>
          {#if speechModel?.error}<p class="feedback error">{speechModel.error}</p>{/if}
          <Button size="xs" on:click={() => speechModelAction("download")} disabled={modelBusy}>下载模型</Button>
        {/if}
        {#if modelError}<p class="feedback error" role="alert">{modelError}</p>{/if}
      </div>
    </SettingCard>
    <SettingCard title="大模型" icon="settings">
      <div class="setting-field"><label for="chat-provider">服务</label><Select id="chat-provider" items={chatProviders.map(provider => ({ value: provider.id, name: provider.name }))} bind:value={chatProvider} on:change={changeProvider} placeholder="请选择大模型服务" disabled={voiceLoading || chatSaving} /></div>
      {#if chatProvider === "thirdparty"}
      <div class="setting-field"><label for="chat-base-url">接口地址</label><Input id="chat-base-url" bind:value={chatBaseUrl} on:input={changeBaseUrl} on:change={loadModels} placeholder="OpenAI 兼容的 Base URL，如 https://api.example.com/v1" autocomplete="off" spellcheck="false" maxlength={512} disabled={voiceLoading || chatSaving} /></div>
      {#if endpointChanged && chatKeys.thirdparty}<p class="setting-help">接口地址已更改，请重新填写 API Key。</p>{/if}
      {/if}
      {#if chatProvider}
      <div class="setting-field"><label for="chat-api-key">{providerName} API Key<span>{chatHasKey ? "已保存" : "待设置"}</span></label><Input id="chat-api-key" type="password" bind:value={chatApiKey} on:change={loadModels} placeholder={chatHasKey ? "已保存；输入新 Key 可替换" : "sk-…"} autocomplete="off" spellcheck="false" maxlength={512} disabled={voiceLoading || chatSaving} /></div>
      <div class="setting-field"><label for="chat-model">模型<button type="button" class="link-button" on:click={loadModels} disabled={!canListModels || modelsLoading}>{modelsLoading ? "获取中…" : chatModels.length ? "刷新列表" : "获取模型列表"}</button></label>
        {#if chatProvider === "thirdparty" && modelsError}
          <Input id="chat-model" bind:value={chatModel} on:change={changeModel} placeholder="无法获取列表时可直接填写模型名称" autocomplete="off" spellcheck="false" maxlength={128} disabled={voiceLoading || chatSaving} />
        {:else}
          <Select id="chat-model" items={modelItems} bind:value={chatModel} on:change={changeModel} placeholder={modelsLoading ? "正在获取模型列表…" : canListModels ? "请选择模型" : "填写 API Key 后获取模型列表"} disabled={voiceLoading || chatSaving || !modelItems.length} />
        {/if}
      </div>
      {#if modelsError}<p class="feedback error" role="alert">{modelsError}</p>{/if}
      {#if chatModel}
      <div class="setting-field"><label for="chat-context-window">上下文窗口（token）</label>
        <Input id="chat-context-window" type="number" min={4096} max={10000000} step={1} bind:value={chatContextWindow} disabled={voiceLoading || chatSaving} aria-describedby="chat-context-help" />
      </div>
      <p id="chat-context-help" class="setting-help">对话达到窗口约 80% 时自动压缩较早内容；token 数为估算值。未提供模型信息时可按服务实际限制修改。
        {#if listedContextWindow && listedContextWindow !== Number(chatContextWindow)}<button type="button" class="link-button" on:click={() => { chatContextWindow = listedContextWindow; }} disabled={voiceLoading || chatSaving}>使用模型值（{listedContextWindow}）</button>{/if}
      </p>
      {/if}
      {#if chatModel && typeof listedVision === "boolean"}
      <p class="setting-help">{listedVision ? "支持图片，可以查看桌面" : "不支持图片，无法查看桌面"}</p>
      {:else if chatModel}
      <SettingToggle label="支持图片输入" bind:checked={chatVision} disabled={voiceLoading || chatSaving} />
      {/if}
      {/if}
      {#if chatProvider === "deepseek"}
      <p class="setting-help">网页搜索与读取会复用此 Key 调用 DeepSeek 官方 Search / Fetch API，可能产生独立于对话的按次费用。</p>
      {:else if chatProvider}
      <p class="setting-help">网页搜索使用免 Key 的 DuckDuckGo，网页读取由本机提取基础文本；不支持登录或需要 JavaScript 的页面。</p>
      {/if}
      <div class="setting-actions"><Button size="sm" on:click={saveChatSettings} disabled={voiceLoading || chatSaving || !chatProvider}>{chatSaving ? "保存中…" : "保存大模型设置"}</Button>{#if chatProvider && chatHasKey && chatProvider === savedProvider}<Button size="sm" color="alternative" on:click={removeChatKey} disabled={voiceLoading || chatSaving}>移除 Key</Button>{/if}</div>
      {#if voiceError || chatError}<p class="feedback error" role="alert">{chatError || voiceError}</p>{/if}
      {#if chatMessage}<p class="feedback success" role="status">{chatMessage}</p>{/if}
    </SettingCard>
    <SettingCard title="对话与工具状态" description="查看最近的回复和执行结果" icon="spark">
      <p class="setting-help">可调整声音、显示、桌面互动、通知、轮盘和装扮，查看桌面、查询游戏数据、安排或取消任务、升级属性、搜索 B 站和公开网页、读取网页正文，以及用默认浏览器打开网页。B 站搜索使用当前登录账号；查看桌面会把截图发给所选大模型，Mac 首次使用需允许录屏权限。</p>
      {#if voiceStatus?.message}<p class="feedback" class:error={voiceStatus.state === "error"} aria-live="polite">{voiceStatus.message}</p>{/if}
      {#if voiceStatus?.reply}<p class="voice-reply">{voiceStatus.reply}</p>{/if}
      {#if voiceStatus?.last_tool}
        <div class="voice-tool"><strong>{voiceStatus.last_tool.label} · {voiceStatus.last_tool.ok ? "完成" : "失败"}</strong>
          {#if voiceStatus.last_tool.error}<p class="feedback error">{voiceStatus.last_tool.error}</p>{/if}
          {#if voiceStatus.last_tool.url}<p><a href={voiceStatus.last_tool.url} target="_blank" rel="noopener noreferrer">{voiceStatus.last_tool.url}</a></p>{/if}
          {#each (voiceStatus.last_tool.results || []) as source}{#if source.url}<p><a href={source.url} target="_blank" rel="noopener noreferrer">{source.title || source.url}</a></p>{/if}{/each}
        </div>
      {/if}
    </SettingCard>
    <SettingCard title="对话记录" description="管理保存在本机的聊天内容" icon="chat">
      <p class="setting-help">清空后，本机保存的对话文字和工具调用摘要将被删除，且无法恢复。当前语音会话也会断开，下次对话时轴伊不会记得之前的内容。</p>
      <div class="setting-actions">
        {#if historyConfirm}
          <Button size="sm" color="red" on:click={clearHistory} disabled={historyClearing}>{historyClearing ? "清空中…" : "确认清空"}</Button>
          <Button size="sm" color="alternative" on:click={() => historyConfirm = false} disabled={historyClearing}>取消</Button>
        {:else}
          <Button size="sm" color="alternative" on:click={() => { historyConfirm = true; historyMessage = ""; historyError = ""; }}>清空对话记录</Button>
        {/if}
      </div>
      {#if historyError}<p class="feedback error" role="alert">{historyError}</p>{/if}
      {#if historyMessage}<p class="feedback success" role="status">{historyMessage}</p>{/if}
    </SettingCard>
</div>

<style>
  .voice-settings { display: flex; flex-direction: column; gap: 16px; }
  .link-button { color: var(--green-ink); text-decoration: underline; padding: 0 2px; }
  .link-button:disabled { color: var(--muted); text-decoration: none; }
  .model-progress-row { display: flex; align-items: center; gap: 10px; margin: 4px 0 2px; }
  .model-progress { display: block; flex: 1; min-width: 0; height: 8px; border: 0; border-radius: 8px; overflow: hidden; background: #edf2e4; }
  .model-progress::-webkit-progress-bar { background: #edf2e4; border-radius: 8px; }
  .model-progress::-webkit-progress-value { background: var(--green-gradient); border-radius: 8px; transition: width .3s ease; }
  .model-progress::-moz-progress-bar { background: #8dce38; border-radius: 8px; }
  .device-row { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 12px; margin-top: 4px; }
  @media (max-width: 420px) { .device-row { grid-template-columns: 1fr; gap: 0; } }
  /* A compact dropdown that reads as part of the shortcut sentence. */
  .voice-shortcut .mode-select { display: inline-block; min-height: 0; height: 22px; padding: 0 20px 0 8px; margin-right: 2px; vertical-align: 1px;
    font-size: 11px; font-weight: 800; line-height: 20px; color: var(--green-ink); cursor: pointer;
    border: 1px solid #cfe2b7; border-radius: 6px; background-color: #f4f9ea; box-shadow: 0 1px 0 #d8e7c6;
    appearance: none; -webkit-appearance: none; background-repeat: no-repeat; background-position: right 6px center; background-size: 8px 8px;
    background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 10 6'%3E%3Cpath d='M1 1l4 4 4-4' fill='none' stroke='%23578a27' stroke-width='1.6' stroke-linecap='round' stroke-linejoin='round'/%3E%3C/svg%3E"); }
  .voice-shortcut .mode-select:hover:not(:disabled) { border-color: #a0c46e; }
  .voice-shortcut .mode-select:disabled { cursor: default; opacity: .7; }
  .voice-shortcut .shortcut-button { display: inline-block; height: 22px; padding: 0 8px; margin-right: 2px; vertical-align: 1px;
    font-size: 11px; font-weight: 800; line-height: 20px; color: var(--green-ink); cursor: pointer;
    border: 1px dashed #a0c46e; border-radius: 6px; background: #fff; box-shadow: 0 1px 0 #d8e7c6; }
  .voice-shortcut .shortcut-button:hover:not(:disabled) { border-style: solid; }
  .voice-shortcut .shortcut-button.recording { border-style: solid; border-color: #79c91b; background: #f4f9ea; animation: shortcut-recording 1.2s ease-in-out infinite; }
  .voice-shortcut .shortcut-button:disabled { cursor: default; opacity: .7; }
  .voice-shortcut .shortcut-help { margin-top: 0; }
  @keyframes shortcut-recording { 50% { box-shadow: 0 0 0 3px rgba(121, 201, 27, .2); } }
</style>
