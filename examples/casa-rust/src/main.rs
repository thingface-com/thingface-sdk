//! A casa do guia "O esquema" (docs/esquema.md), em Rust: um termômetro, uma lâmpada com intensidade e um portão. O casa.json
//! diz o que a placa tem e o que ela faz; a compilação (build.rs) tira dele o módulo `casa`, que este programa usa, e o
//! web/casa.js, que a página usa. A mesma casa em C: examples/casa. O que ligar em cada pino: README.md.

use std::time::{Duration, Instant};

use esp_idf_svc::eventloop::EspSystemEventLoop;
use esp_idf_svc::hal::gpio::{Input, Output, PinDriver, Pins, Pull};
use esp_idf_svc::hal::ledc::config::{Resolution, TimerConfig};
use esp_idf_svc::hal::ledc::{LedcDriver, LedcTimerDriver, LEDC};
use esp_idf_svc::hal::peripherals::Peripherals;
use esp_idf_svc::hal::units::Hertz;
use esp_idf_svc::nvs::EspDefaultNvsPartition;
use esp_idf_svc::sys::EspError;
use esp_idf_svc::wifi::{BlockingWifi, ClientConfiguration, Configuration, EspWifi};
use log::{info, warn};

devui::schema!(casa); // gerado do casa.json

/// O local.env, pelo build.rs.
mod local {
    include!(concat!(env!("OUT_DIR"), "/local.rs"));
}

// a página, dentro do firmware
static PAGINA: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.dvu"));
static MANIFESTO: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/bundle/bundle.manifest.json"));

fn main() {
    esp_idf_svc::sys::link_patches();
    esp_idf_svc::log::EspLogger::initialize_default();
    let perifericos = Peripherals::take().unwrap();
    let eventos = EspSystemEventLoop::take().unwrap();
    let nvs = EspDefaultNvsPartition::take().unwrap();
    let wifi = EspWifi::new(perifericos.modem, eventos.clone(), Some(nvs)).unwrap();
    wifi_begin(BlockingWifi::wrap(wifi, eventos).unwrap()).unwrap();

    let mut placa = Placa::nova(perifericos.pins, perifericos.ledc).unwrap();
    let mut thing = casa::begin(config()).unwrap();
    loop {
        placa.lampada(thing.lampada.intensidade); // a página pode ter mudado
        thing.temperatura = placa.temperatura();
        thing.portao.aberto = placa.portao_esta_aberto();

        if placa.botao_apertado() {
            placa.abrir_por_segundos(5);
            thing.ui.portao.abrir(casa::PortaoAbrirParams { tempo: 5 }); // avisa as telas abertas
        }
        thing.loop_for(&mut placa, Duration::from_millis(20)); // atende os pedidos e dorme até 20 ms
    }
}

impl casa::Actions for Placa {
    // a página chamou
    fn portao_abrir(&mut self, _thing: &mut casa::Thing, p: casa::PortaoAbrir) -> casa::Answer {
        if !self.tem_energia() {
            return p.sem_energia(); // o motivo declarado no esquema
        }
        self.abrir_por_segundos(p.tempo);
        p.ok()
    }
}

fn config() -> devui::Config {
    let mut config = devui::Config {
        bundle: Some((PAGINA, MANIFESTO)),
        // a chave do produto; sem ela, a placa funciona sem produto, e não há histórico nem API
        project_key: local::PROJECT_KEY,
        // a P4 não tem rádio, e o SDK sorteia pelo ADC: um programa que o use para aqui, com `true`, e volta com `false`
        adc_hold: if cfg!(esp32p4) { Some(|_| ()) } else { None },
        ..Default::default()
    };
    if let Some(host) = local::HOST {
        // só num build de desenvolvimento (sdkconfig.dev): uma nuvem de teste
        (config.host, config.port, config.ca_pem) = (host, local::PORT, local::CA);
    }
    config
}

/// Entra na rede e volta a entrar quando ela cai, numa thread própria. O SDK se conecta sozinho quando há rede.
fn wifi_begin(mut wifi: BlockingWifi<EspWifi<'static>>) -> Result<(), EspError> {
    wifi.set_configuration(&Configuration::Client(ClientConfiguration {
        ssid: local::WIFI_SSID.try_into().expect("DEVUI_WIFI_SSID: até 32 bytes"),
        password: local::WIFI_PASS.try_into().expect("DEVUI_WIFI_PASS: até 64 bytes"),
        ..Default::default()
    }))?;
    wifi.start()?;
    let laco = move || loop {
        if !wifi.is_connected().unwrap_or(false) {
            match wifi.connect().and_then(|_| wifi.wait_netif_up()) {
                Ok(()) => info!("Wi-Fi: na rede"),
                Err(e) => warn!("Wi-Fi: sem rede ({e}); nova tentativa em 5 s"),
            }
        }
        std::thread::sleep(Duration::from_secs(5));
    };
    std::thread::Builder::new().name("wifi".into()).stack_size(6144).spawn(laco).expect("a thread do Wi-Fi");
    Ok(())
}

// ---- o que está ligado na placa ---------------------------------------------------------------------------------------------

struct Placa {
    lampada: LedcDriver<'static>,       // pino 4: um LED com resistor de 220 ohms
    portao: PinDriver<'static, Output>, // pino 2: ligado enquanto o portão está aberto; num produto, o relé do motor
    energia: PinDriver<'static, Input>, // pino 5: ligado ao GND, faz de conta que faltou energia no motor
    botao: PinDriver<'static, Input>,   // o botão BOOT da placa
    botao_antes: (bool, Instant),       // como estava, e desde quando
    fecha: Option<Instant>,
    inicio: Instant,
}

impl Placa {
    fn nova(pinos: Pins, ledc: LEDC) -> Result<Placa, EspError> {
        // 8 bits: de 0 a 255, como o campo do esquema
        let timer = TimerConfig::new().frequency(Hertz(1000)).resolution(Resolution::Bits8);
        #[cfg(any(esp32c3, esp32c6))]
        let boot = pinos.gpio9;
        #[cfg(esp32p4)]
        let boot = pinos.gpio35;
        #[cfg(not(any(esp32c3, esp32c6, esp32p4)))]
        let boot = pinos.gpio0;
        Ok(Placa {
            lampada: LedcDriver::new(ledc.channel0, LedcTimerDriver::new(ledc.timer0, &timer)?, pinos.gpio4)?,
            portao: PinDriver::output(pinos.gpio2)?,
            energia: PinDriver::input(pinos.gpio5, Pull::Up)?,
            botao: PinDriver::input(boot, Pull::Up)?,
            botao_antes: (false, Instant::now()),
            fecha: None,
            inicio: Instant::now(),
        })
    }

    fn lampada(&mut self, intensidade: u8) {
        self.lampada.set_duty(intensidade.into()).unwrap();
    }

    /// Uma temperatura de mentira, que sobe e desce 2 graus em 10 minutos. Troque pela leitura do seu sensor; se ela falhar,
    /// devolva `f32::NAN`, e a página mostra que não há valor.
    fn temperatura(&self) -> f32 {
        let volta = (self.inicio.elapsed().as_millis() % 600_000) as f32 / 600_000.0;
        23.0 + 2.0 * (volta * core::f32::consts::TAU).sin()
    }

    fn tem_energia(&self) -> bool {
        self.energia.is_high()
    }

    fn abrir_por_segundos(&mut self, segundos: u16) {
        self.fecha = Some(Instant::now() + Duration::from_secs(segundos.into()));
    }

    /// Se o portão está aberto; e põe o pino dele de acordo.
    fn portao_esta_aberto(&mut self) -> bool {
        let aberto = self.fecha.is_some_and(|fim| Instant::now() < fim);
        self.portao.set_level(aberto.into()).unwrap();
        aberto
    }

    /// `true` uma vez a cada aperto.
    fn botao_apertado(&mut self) -> bool {
        let agora = self.botao.is_low();
        let (antes, desde) = self.botao_antes;
        if agora == antes || desde.elapsed() < Duration::from_millis(30) {
            return false; // o contato treme por uns instantes
        }
        self.botao_antes = (agora, Instant::now());
        agora
    }
}
