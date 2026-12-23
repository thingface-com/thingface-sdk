// The board of visual/web in the simulator of thingface-js (docs/aparencia.md says how to run it): a greenhouse with
// made-up readings, one every 2 s.
export default function (device) {
  const s = { temp: 23.4, umid: 62, nivel: 18, bomba: false, alvo: 24, nome: "Tomates" };
  let n = 0;
  // nothing leaves a board that is offline (the panel's button takes it down)
  const mandar = (session) => device.online && device.send({ ...s }, { state: true, ...(session ? { session } : {}) });
  device.on("open", (aba) => mandar(aba.session));
  device.on("message", (m) => {
    if (typeof m?.bomba === "boolean") s.bomba = m.bomba;
    if (Number.isFinite(m?.alvo)) s.alvo = Math.min(32, Math.max(16, m.alvo));
    if (typeof m?.nome === "string") s.nome = m.nome.slice(0, 24);
    mandar();
  });
  setInterval(() => {
    n++;
    s.temp = Math.round((s.temp + (s.alvo - s.temp) * 0.08 + Math.sin(n / 3) * 0.3) * 10) / 10;
    s.umid = Math.round(60 + Math.sin(n / 5) * 12);
    mandar();
  }, 2000).unref?.();
}
