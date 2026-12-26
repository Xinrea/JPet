import speedIcon from "./assets/at-sp.png";
import enduranceIcon from "./assets/at-end.png";
import strengthIcon from "./assets/at-str.png";
import willIcon from "./assets/at-will.png";
import intellectIcon from "./assets/at-int.png";

// Shared metadata for the five growth attributes, defined in display order.
export const attributeMeta = {
  speed: { name: "速度", icon: speedIcon, description: "影响任务完成所需的时间", color: "#6bb8c5" },
  endurance: { name: "耐力", icon: enduranceIcon, description: "任务所需的基础属性", color: "#e58ca4" },
  strength: { name: "力量", icon: strengthIcon, description: "任务所需的基础属性", color: "#e8ad51" },
  will: { name: "毅力", icon: willIcon, description: "影响任务完成的成功率", color: "#9e9bd0" },
  intellect: { name: "智力", icon: intellectIcon, description: "影响经验获取的效率", color: "#80b554" },
};

export const attributeKeys = Object.keys(attributeMeta);
