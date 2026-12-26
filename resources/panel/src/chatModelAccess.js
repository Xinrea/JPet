export function chatModelAccess(provider, baseUrl, apiKey, keys, savedUrl) {
  const thirdParty = provider === "thirdparty";
  const endpoint = baseUrl.trim();
  const endpointChanged = thirdParty && endpoint !== savedUrl;
  const chatHasKey = !!keys[provider] && !endpointChanged;
  // OpenRouter lists models without a key; other providers need a saved or typed one.
  const canListModels = !!provider && (!thirdParty || !!endpoint) &&
    (provider === "openrouter" || chatHasKey || !!apiKey.trim());
  return { endpointChanged, chatHasKey, canListModels };
}
