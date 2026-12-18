import { useEffect } from "react";

/** Refresh the local design kit after React commits a route. Public assets are
 * deliberately excluded from Vite's bundle so production stays fully local. */
export function useSkillKit(system = false) {
  useEffect(() => {
    let active = true;
    const frame = requestAnimationFrame(async () => {
      const motionPath = "/assets/motion/motion.js";
      const motion = await import(/* @vite-ignore */ motionPath);
      if (active) motion.refresh();
      if (system) {
        const systemPath = "/assets/system.js";
        const kit = await import(/* @vite-ignore */ systemPath);
        if (active) kit.default.init();
      }
    });
    return () => { active = false; cancelAnimationFrame(frame); };
  }, [system]);
}
