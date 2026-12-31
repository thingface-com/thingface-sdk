// Uma leitura da localização, a cada toque. A posição vem para a página, e só vai à placa se a página mandar.
import { dev, dizer, explicar, mostrarSeHouver, permitido, phone } from './celular.js';

mostrarSeHouver('localizacao', 'location');

document.getElementById('localizacao-ler').addEventListener('click', async () => {
  try {
    if (!await permitido('localizacao', 'location')) return;
    const { lat, lon, accuracy_m, at } = await phone.location.once(); // `at` em segundos desde 1970
    const quando = new Date(at * 1000).toLocaleTimeString();
    dizer('localizacao', `${lat.toFixed(5)}, ${lon.toFixed(5)}, com erro de até ${Math.round(accuracy_m)} m, às ${quando}.`);
    await dev.send({ local: { lat, lon } });
  } catch (e) {
    dizer('localizacao', explicar(e));
  }
});
