// The board of examples/celular in the simulator of thingface-js (README.md says how to run it): what the three sketches
// of the guide do (arduino/examples/AvisoNoCelular, AlertaNoCelular and AlarmesDaPlaca). The gate opens 5 s after the page
// opens for the first time, and the water leaks 10 s later.
const NOMES = { 1: "o alarme tocou", 2: "o alarme parou", 3: "soneca", 4: "o alerta parou", 5: "pediram socorro", 6: "o socorro acabou" };

export default function (device) {
  device.alarms.set([
    { id: "manha", text: "Remédio da manhã", note: "1 comprimido, com água", time: "08:00", days: [1, 2, 3, 4, 5, 6, 7] },
    { id: "almoco", text: "Vitamina", time: "12:30", days: [1, 2, 3, 4, 5] },
  ], { tag: "remedios-1" });

  let aberta = false;
  device.on("open", () => {
    if (aberta) return;
    aberta = true;
    setTimeout(() => device.log("aviso:", device.notify("O portão abriu", { kind: 1 })), 5000).unref();
    setTimeout(() => device.log("alerta:", device.notify("Vazamento na cozinha", { kind: 2, level: "alert" })), 15000).unref();
  });
  device.on("message", (m) => {
    if (m?.local) device.log("a página mandou a posição do celular");
  });
  device.on("phone", ({ kind, ref }) => device.log(NOMES[kind] ?? `aconteceu ${kind}`, ref ?? ""));
}
