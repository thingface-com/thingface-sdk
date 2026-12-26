// The board of examples/rotas in the simulator of thingface-js (README.md says how to run it): a watering controller
// with a made-up schedule. It answers each command after doing it, and sends its whole state to every tab.
export default function (device) {
  const s = {
    umidade: 41,
    agenda: [{ id: 1, hora: "06:00", minutos: 10 }, { id: 2, hora: "18:30", minutos: 15 }],
    regas: [{ quando: "Ontem, 18:30", minutos: 15 }, { quando: "Ontem, 06:00", minutos: 10 }],
  };
  // nothing leaves a board that is offline (the panel's button takes it down)
  const mandar = (session) => device.online && device.send(structuredClone(s), { state: true, ...(session ? { session } : {}) });
  const fazer = (m) => {
    if (m?.regar === true) {
      s.regas.unshift({ quando: "Agora há pouco", minutos: 5 });
      s.regas.length = Math.min(s.regas.length, 10);
      return true;
    }
    if (m?.salvar) {
      const { id, hora, minutos } = m.salvar;
      const item = s.agenda.find((x) => x.id === id);
      if (!item || !/^([01]\d|2[0-3]):[0-5]\d$/.test(hora) || !Number.isInteger(minutos) || minutos < 1 || minutos > 120) return false;
      Object.assign(item, { hora, minutos });
      return true;
    }
    if (Number.isInteger(m?.apagar)) {
      const i = s.agenda.findIndex((x) => x.id === m.apagar);
      if (i >= 0) s.agenda.splice(i, 1);
      return i >= 0;
    }
    return false;
  };
  device.on("open", (aba) => mandar(aba.session));
  device.on("message", (m, meta) => {
    const ok = fazer(m);
    if (meta.request) meta.reply({ ok });
    if (ok) mandar();
  });
}
