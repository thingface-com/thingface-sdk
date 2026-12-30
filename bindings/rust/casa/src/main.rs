//! A casa: uma temperatura, uma lâmpada com intensidade e um portão, com o esquema em `casa.json`. Num computador, o que
//! está ligado na placa é de mentira: a parte de baixo do arquivo.
//!
//!     cargo run -- <pasta de dados> [pk_...]
//!
//! ENDPOINT_HOST, ENDPOINT_PORT e ENDPOINT_CA (um arquivo PEM) apontam para um gateway de teste.

use std::time::Duration;

devui::schema!(casa); // gerado de casa.json

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut args = std::env::args().skip(1);
    let mut config = devui::Config::new(args.next().ok_or("uso: casa <pasta de dados> [pk_...]")?, env!("CARGO_PKG_VERSION"));
    config.project_key = args.next(); // a chave do produto
    config.endpoint = endpoint_de_teste()?;
    devui::on_event(Some(Box::new(|e| match e {
        devui::Event::PairCode { code, url, .. } => println!("pareie com {}-{} {}", &code[..4], &code[4..], url.unwrap_or("")),
        e => println!("{e:?}"),
    })));

    let mut placa = Placa::nova();
    let mut thing = casa::begin(config)?;
    match devui::pair_begin() {
        Err(devui::Error::HasOwner) => (),
        r => r?,
    }
    loop {
        placa.lampada(thing.lampada.intensidade); // o front pode ter mudado
        thing.temperatura = placa.temperatura();
        thing.portao.aberto = placa.portao_esta_aberto();

        if placa.botao_apertado() {
            placa.abrir_por_segundos(5);
            thing.ui.portao.abrir(casa::PortaoAbrirParams { tempo: 5 }); // avisa as telas abertas
        }
        thing.loop_for(&mut placa, Duration::from_millis(50));
    }
}

impl casa::Actions for Placa {
    // o front chamou
    fn portao_abrir(&mut self, _thing: &mut casa::Thing, p: casa::PortaoAbrir) -> casa::Answer {
        if !self.tem_energia {
            return p.sem_energia(); // o motivo declarado no esquema
        }
        self.abrir_por_segundos(p.tempo);
        p.ok()
    }
}

// ---- o que está ligado na placa ---------------------------------------------------------------------------------------------

use std::time::Instant;

struct Placa {
    inicio: Instant,
    fecha: Option<Instant>,
    intensidade: u8,
    tem_energia: bool,
    linhas: std::sync::mpsc::Receiver<String>,
}

impl Placa {
    /// O botão é a tecla Enter; "energia" liga e desliga a do portão.
    fn nova() -> Placa {
        let (envia, linhas) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            for linha in std::io::stdin().lines().map_while(Result::ok) {
                let _ = envia.send(linha);
            }
        });
        Placa { inicio: Instant::now(), fecha: None, intensidade: 0, tem_energia: true, linhas }
    }

    fn lampada(&mut self, intensidade: u8) {
        if intensidade != self.intensidade {
            println!("lampada em {intensidade}");
            self.intensidade = intensidade;
        }
    }

    fn temperatura(&self) -> f32 {
        22.0 + (self.inicio.elapsed().as_secs() % 60) as f32 / 10.0
    }

    fn portao_esta_aberto(&self) -> bool {
        self.fecha.is_some_and(|t| Instant::now() < t)
    }

    fn botao_apertado(&mut self) -> bool {
        match self.linhas.try_recv().as_deref().map(str::trim) {
            Ok("energia") => {
                self.tem_energia = !self.tem_energia;
                false
            }
            r => r.is_ok(),
        }
    }

    fn abrir_por_segundos(&mut self, s: u16) {
        println!("portao aberto por {s} s");
        self.fecha = Some(Instant::now() + Duration::from_secs(s.into()));
    }
}

fn endpoint_de_teste() -> Result<Option<devui::Endpoint>, Box<dyn std::error::Error>> {
    let Ok(host) = std::env::var("ENDPOINT_HOST") else { return Ok(None) };
    let ca = std::fs::read_to_string(std::env::var("ENDPOINT_CA")?)?;
    Ok(Some(devui::Endpoint::new(host, std::env::var("ENDPOINT_PORT")?.parse()?, ca)))
}
