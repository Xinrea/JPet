import { onMount } from "svelte";

// Run only while this page is mounted and its WebView is visible.
export function visibleInterval(callback, delay, immediate = true) {
  onMount(() => {
    let timer;
    function sync() {
      clearInterval(timer);
      if (document.hidden) return;
      if (immediate) callback();
      timer = setInterval(callback, delay);
    }
    sync();
    document.addEventListener("visibilitychange", sync);
    return () => {
      document.removeEventListener("visibilitychange", sync);
      clearInterval(timer);
    };
  });
}
