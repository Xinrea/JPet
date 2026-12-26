<script>
  import { attributeMeta } from "../attributes.js";

  export let attribute = "endurance";
  export let value = 0;
  export let fullfill = false;

  $: meta = attributeMeta[attribute];
</script>

<span class="attribute" class:lack={!fullfill}>
  {#if meta?.icon}<img class="at-icon" src={meta.icon} alt="" />{/if}
  {meta?.name ?? (attribute === "exp" ? "经验" : "")} {value}{fullfill ? "" : "（不足）"}
</span>

<style>
  .attribute { display: inline-flex; align-items: center; gap: 3px; margin-right: 6px; font-size: 12px; color: var(--green-ink); white-space: nowrap; }
  .at-icon {
    display: inline;
    width: 1rem;
    height: 1rem;
    filter: brightness(50%) sepia(100) saturate(100) hue-rotate(130deg)
      opacity(0.6);
  }

  .lack {
    color: #b83d56;
  }
</style>
