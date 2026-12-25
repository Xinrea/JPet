<script>
  import endIcon from "../assets/at-end.png";
  import speedIcon from "../assets/at-sp.png";
  import strengthIcon from "../assets/at-str.png";
  import willIcon from "../assets/at-will.png";
  import intellectIcon from "../assets/at-int.png";

  export let attribute = "endurance";
  export let value = 0;
  export let fullfill = false;

  let iconMap = {
    endurance: endIcon,
    speed: speedIcon,
    strength: strengthIcon,
    will: willIcon,
    intellect: intellectIcon,
  };

  let attributeDesc = {
    endurance: "耐力",
    speed: "速度",
    strength: "力量",
    will: "毅力",
    intellect: "智力",
    exp: "经验",
  };
</script>

<span class="attribute" class:lack={!fullfill}>
  {#if iconMap[attribute]}<img class="at-icon" src={iconMap[attribute]} alt="" />{/if}
  {attributeDesc[attribute]} {value}{fullfill ? "" : "（不足）"}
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
