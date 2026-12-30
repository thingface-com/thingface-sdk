use crate::thing::sys::*;
use crate::{casa, listas, so_actions, so_estado, so_set, tipos, Error, Role};
use std::ffi::{c_char, CStr};
use std::mem::{offset_of, size_of};
use std::net::Ipv4Addr;
use std::sync::{Mutex, MutexGuard};
use std::time::Duration;

extern "C" {
    static mut cloud_now: u32;
    static mut cloud_begin_error: i32;
    static cloud_version: [c_char; 40];
    static cloud_config: *const crate::sys::devui_config_t;
    static cloud_waited: u32;
    static cloud_contract: *const devui_thing_contract_t;
    static cloud_borrowed: i32;
    static mut cloud_no_memory: bool;
    fn cloud_ask(kind: u8, body: *const u8, len: u32, role: u8, from: u8);
    fn cloud_last(what: i32, len: *mut u32) -> *const u8;
    fn cloud_failures() -> i32;
    static layout_of_sdk: [usize; 34];
    static layout_of_sdk_count: usize;
}

/// One program at a time: there is one engine, and one object. At the end, what the cloud saw wrong is the test's failure.
struct Alone(#[allow(dead_code)] MutexGuard<'static, ()>);

fn alone() -> Alone {
    static ONE: Mutex<()> = Mutex::new(());
    let g = ONE.lock().unwrap_or_else(|e| e.into_inner());
    unsafe {
        cloud_now = 1000;
        cloud_begin_error = 0;
    }
    Alone(g)
}

impl Drop for Alone {
    fn drop(&mut self) {
        if !std::thread::panicking() {
            assert_eq!(unsafe { cloud_failures() }, 0, "the CHECK of c/cloud.c, above");
        }
    }
}

fn hex(b: &[u8]) -> String {
    b.iter().map(|x| format!("{x:02x}")).collect()
}

fn bytes(h: &str) -> Vec<u8> {
    (0..h.len()).step_by(2).map(|i| u8::from_str_radix(&h[i..i + 2], 16).unwrap()).collect()
}

const OPERATOR: (u8, u8) = (2, 1);

/// The request waits for the next loop. `body` is what comes after the mark.
fn ask(kind: u8, body: &str, (role, from): (u8, u8)) {
    let body = bytes(body);
    unsafe { cloud_ask(kind, body.as_ptr(), body.len() as u32, role, from) };
}

fn last(what: i32, from: usize) -> String {
    let mut n = 0;
    unsafe { hex(std::slice::from_raw_parts(cloud_last(what, &mut n), n as usize).get(from..).unwrap_or(&[])) }
}

/// The answer to the last request; "" when there is none yet.
fn reply() -> String {
    last(0, 0)
}

/// The last action to the front, after the kind and the mark.
fn sent() -> String {
    last(1, 5)
}

/// The last message of the state, after the version and the number: a change, its bits and its values.
fn state() -> String {
    last(2, 5)
}

const NOW: Duration = Duration::ZERO;

#[derive(Default)]
struct Portao {
    energia: bool,
    abertos: Vec<u16>,
    mudou: Vec<u8>,
    na_mudanca: Option<casa::Answer>, // None: novo.invalid()
}

impl casa::Actions for Portao {
    fn portao_abrir(&mut self, thing: &mut casa::Thing, p: casa::PortaoAbrir) -> casa::Answer {
        assert_eq!((p.role, p.who, p.from), (Role::Operator, "0a1b2c3d4e5f6071", if p.tempo == 120 { casa::Origin::Api } else { casa::Origin::People }));
        if !self.energia {
            return p.sem_energia();
        }
        self.abertos.push(p.tempo);
        thing.portao.aberto = true;
        if p.tempo == 120 {
            return p.later();
        }
        p.ok()
    }

    fn set(&mut self, thing: &mut casa::Thing, novo: casa::Set) -> casa::Answer {
        assert_ne!(thing.lampada.intensidade, novo.lampada.intensidade); // the state is still the one before
        assert_eq!(novo.role, Role::Operator);
        self.na_mudanca.unwrap_or(novo.invalid())
    }

    fn changed(&mut self, thing: &mut casa::Thing) {
        self.mudou.push(thing.lampada.intensidade);
    }
}

#[test]
fn the_house() {
    let _g = alone();
    let mut porta = Portao::default();
    let mut thing = casa::begin(42).unwrap();
    unsafe {
        assert_eq!(CStr::from_ptr(&raw const cloud_version as *const c_char).to_str(), Ok(env!("CARGO_PKG_VERSION")));
        assert!(!cloud_config.is_null());
    }
    assert!(thing.temperatura.is_nan());
    thing.temperatura = 21.5;
    thing.loop_for(&mut porta, Duration::from_millis(50));
    assert_eq!(unsafe { cloud_waited }, 50);

    ask(0xE1, "000500", OPERATOR);
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), porta.abertos.len(), thing.portao.aberto), ("e20100", 0, false));
    porta.energia = true;
    ask(0xE1, "000500", OPERATOR);
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), porta.abertos.as_slice(), thing.portao.aberto), ("e200", &[5][..], true));
    ask(0xE1, "007800", (2, 2));
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), porta.abertos.len()), ("", 2)); // later
    assert!(thing.done.portao.abrir.ok());
    assert_eq!(reply(), "e200");
    assert!(!thing.done.portao.abrir.ok()); // nobody waits any more
    ask(0xE1, "007800", (2, 2));
    thing.loop_for(&mut porta, NOW);
    assert!(reply().is_empty() && thing.done.portao.abrir.sem_energia());
    assert_eq!(reply(), "e20100");

    ask(0xE1, "007900", OPERATOR); // 121 s: the engine's, not the program's
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), porta.abertos.len()), ("e20200", 3));

    ask(0xE0, "017d", OPERATOR);
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), thing.lampada.intensidade, porta.mudou.len()), ("e202ff", 0, 0));
    porta.na_mudanca = Some(casa::Answer::UNSUPPORTED); // for the engine it would be to have no function, and to apply it
    ask(0xE0, "017d", OPERATOR);
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), thing.lampada.intensidade, porta.mudou.len()), ("e202ff", 0, 0));
    porta.na_mudanca = Some(casa::Answer::OK);
    ask(0xE0, "017d", OPERATOR);
    thing.loop_for(&mut porta, NOW);
    assert_eq!((reply().as_str(), thing.lampada.intensidade, porta.mudou.as_slice()), ("e200", 125, &[125][..]));
    assert_eq!((thing.temperatura, thing.portao.aberto), (21.5, true)); // what the request did not bring stays

    assert!(thing.ui.portao.abrir(casa::PortaoAbrirParams { tempo: 5 }));
    assert_eq!(sent(), "000500");
}

#[test]
fn there_is_one_object_at_a_time() {
    let _g = alone();
    let thing = casa::begin(1).unwrap();
    assert_eq!(casa::begin(1).err(), Some(Error::InvalidState));
    assert_eq!(so_estado::begin(1).err(), Some(Error::InvalidState));
    drop(thing);
    unsafe { cloud_begin_error = -5 };
    assert_eq!(casa::begin(1).err(), Some(Error::Code(-5)));
    unsafe { cloud_begin_error = 0 };
    let thing = casa::begin(1).unwrap(); // what failed did not keep it
    let thing = std::thread::spawn(move || {
        let mut thing = thing;
        thing.loop_for(&mut Portao::default(), Duration::MAX); // one thread at a time, not always the same
        thing
    })
    .join()
    .unwrap();
    assert_eq!(unsafe { cloud_waited }, u32::MAX);
    drop(thing);
}

#[test]
fn outside_the_loop_there_is_no_function() {
    let _g = alone();
    let mut c: devui_thing_call_t = unsafe { std::mem::zeroed() };
    assert_eq!(unsafe { crate::thing::call(&mut c) }, DEVUI_THING_NONE as u16);
}

struct Tudo {
    vistos: Vec<String>,
}

impl tipos::Actions for Tudo {
    fn origin(&mut self, _: &mut tipos::Thing, _: tipos::Origin_) -> tipos::Answer {
        tipos::Answer::UNSUPPORTED
    }

    fn alarme_salvar(&mut self, thing: &mut tipos::Thing, p: tipos::AlarmeSalvar) -> tipos::Answer {
        self.vistos.push(format!("{:?} {:?} {}", *p, p.role, p.nome));
        thing.rede.nome.set(p.nome);
        if p.volume.is_none() {
            return if p.som == Some("x") { p.loop_() } else { p.cheio() };
        }
        p.ok(tipos::AlarmeSalvarReturns { id: 0x1234, modo: p.modo, nota: Some("bom demais"), media: f32::NAN })
    }

    fn alarme_toca(&mut self, thing: &mut tipos::Thing, p: tipos::AlarmeToca) -> tipos::Answer {
        thing.ui.alarme.toca(tipos::AlarmeTocaParams { id: p.id }); // from inside a function too
        p.ok()
    }

    fn wifi_default(&mut self, _: &mut tipos::Thing, p: tipos::WifiDefault) -> tipos::Answer {
        p.later()
    }

    fn set(&mut self, _: &mut tipos::Thing, novo: tipos::Set) -> tipos::Answer {
        if novo.type_ && novo.modo == tipos::Modo::Self_ {
            return novo.move_();
        }
        if novo.rede.nome == "ruim" {
            return novo.trocados();
        }
        novo.ok()
    }
}

#[test]
fn the_values() {
    let _g = alone();
    let mut thing = tipos::begin(1).unwrap();
    assert!(thing.f.is_nan() && thing.d.is_nan() && thing.d32.is_nan());
    assert_eq!((thing.modo, thing.type_, thing.i32, thing.option), (tipos::Modo::Auto, false, 0, tipos::Option::None));

    thing.rede.nome.set("casa");
    assert!(thing.rede.nome == "casa" && thing.rede.nome != "cas");
    assert_eq!((thing.rede.nome.len(), thing.rede.nome.to_string().as_str()), (4, "casa"));
    for (long, cut) in [("123456789012", "123456789"), ("12345678ão", "12345678"), ("1234567ão", "1234567ã"), ("12345\u{1F600}", "12345\u{1F600}"),
                        ("123456\u{1F600}", "123456"), ("a\0b", "a"), ("", "")] {
        thing.rede.nome.set(String::from(long));
        assert_eq!(&*thing.rede.nome, cut);
    }
    let other = thing.rede.nome;
    thing.rede.nome.set(other);

    assert_eq!((thing.forno.falta.get(), thing.forno.ligado.get()), (0, 1000));
    thing.forno.falta.set(300);
    thing.forno.ligado.set(0);
    unsafe { cloud_now += 12 };
    assert_eq!((thing.forno.falta.get(), thing.forno.ligado.get()), (288, 12));
    unsafe { cloud_now += 1000 };
    assert_eq!(thing.forno.falta.get(), 0);
    thing.forno.falta.set(100_000);
    assert_eq!(thing.forno.falta.get(), 65535);
    thing.forno.falta.set(0);
    assert_eq!(thing.forno.falta.get(), 0);
    thing.forno.ligado.set(100_000); // longer than the board is on
    unsafe { cloud_now += 5 };
    assert_eq!(thing.forno.ligado.get(), 100_005);

    thing.rede.ip.set(Ipv4Addr::new(192, 168, 0, 10));
    assert!(thing.rede.ip == Ipv4Addr::new(192, 168, 0, 10) && thing.rede.ip.to_string() == "192.168.0.10");
    thing.rede.ip = Ipv4Addr::new(10, 0, 0, 1).into();
    assert_eq!(Ipv4Addr::from(thing.rede.ip).octets(), [10, 0, 0, 1]);
    thing.bruto.set([1, 2, 3, 4, 5, 6, 7]);
    assert_eq!(&*thing.bruto, &[1, 2, 3, 4, 5]);
    thing.bruto.set(b"ab");
    assert_eq!((thing.bruto.len(), thing.bruto[1]), (2, b'b'));

    let copy = thing.clone(); // of the variables
    thing.i32 = 7;
    assert_eq!((copy.i32, thing.i32), (0, 7));
    assert!(format!("{:?}", *thing).contains("i32: 7"));
    thing.i32 = 0;
}

#[test]
fn the_requests() {
    let _g = alone();
    let mut tudo = Tudo { vistos: vec![] };
    let mut thing = tipos::begin(1).unwrap();
    let mut said = |thing: &mut tipos::Thing, kind: u8, body: &str, who: (u8, u8)| {
        ask(kind, body, who);
        thing.loop_for(&mut tudo, NOW);
        reply()
    };
    // number 2, once: id, boot; nome "ab", volume 80, no som, modo default, peso empty, chave 1 B, match b
    let full = concat!("02", "0102030405060708", "09090909", "05", "02006162", "50", "01", "00000080", "010009", "01");
    assert_eq!(said(&mut thing, 0xE1, full, (3, 1)), concat!("e200", "01", "3412", "01", "06626f6d206465", "0000c07f"));
    assert_eq!(thing.rede.nome, "ab");
    assert_eq!(said(&mut thing, 0xE1, full, (3, 1)), "e20b"); // `once`: it did not run again
    // the same without the volume, with som "x" and peso 1.0
    let other = concat!("02", "0202030405060708", "09090909", "02", "02006162", "0178", "00", "0a000000", "0000");
    assert_eq!(said(&mut thing, 0xE1, other, (1, 1)), "e20101");
    assert_eq!(said(&mut thing, 0xE1, "010203040506070807", (2, 1)), "e202ff"); // a malformed one is the engine's
    assert_eq!(said(&mut thing, 0xE1, "01", (2, 1)), "e208");
    assert_eq!(said(&mut thing, 0xE1, "03010900", (2, 1)), "e200");
    assert_eq!(sent(), "03010900");
    assert_eq!(said(&mut thing, 0xE1, "0300", (2, 1)), "e200");
    assert_eq!(sent(), "0300");
    assert_eq!(said(&mut thing, 0xE1, "04", (1, 1)), "");
    // type true and modo self: the first two of the ten that change
    assert_eq!(said(&mut thing, 0xE0, "03000101", (2, 1)), "e20101");
    assert_eq!(said(&mut thing, 0xE0, "020001", (2, 1)), "e200");
    assert_eq!(thing.modo, tipos::Modo::Self_);
    assert_eq!(
        tudo.vistos,
        ["AlarmeSalvarParams { nome: \"ab\", volume: Some(80), som: None, modo: Default, peso: None, chave: [9], match_: Some(B) } Reader ab",
         "AlarmeSalvarParams { nome: \"ab\", volume: None, som: Some(\"x\"), modo: Uma, peso: Some(1.0), chave: [], match_: None } Owner ab"]
    );

    assert!(thing.ui.avisar(tipos::AvisarParams { texto: "oi", ..Default::default() }));
    assert_eq!(sent(), "0000026f69");
    assert!(thing.ui.avisar(tipos::AvisarParams { texto: "oi", ip: Some(Ipv4Addr::new(1, 2, 3, 4).into()) }));
    assert_eq!(sent(), "0001026f6901020304");
    assert!(thing.ui.piscar());
    assert_eq!(sent(), "05");
    assert!(thing.done.wifi.default.ok()); // the one that said `later`
    assert!(!thing.done.origin.ok() && !thing.done.alarme.salvar.loop_());
    assert!(!thing.done.alarme.salvar.ok(tipos::AlarmeSalvarReturns { id: 1, media: 1.0, ..Default::default() }));
    thing.modo = tipos::Modo::Auto;
}

#[test]
fn the_smaller_schemas() {
    let _g = alone();
    let mut thing = so_estado::begin(1).unwrap();
    thing.a = 1;
    thing.loop_for(NOW); // nobody asks for anything
    drop(thing);
    let mut thing = so_set::begin(1).unwrap();
    ask(0xE0, "0107", OPERATOR);
    thing.loop_for(&mut (), NOW);
    assert_eq!((reply().as_str(), thing.a), ("e200", 7));
    drop(thing);
    struct Liga(u32);
    impl so_actions::Actions for Liga {
        fn ligar(&mut self, _: &mut so_actions::Thing, p: so_actions::Ligar) -> so_actions::Answer {
            self.0 += 1;
            p.ok()
        }
        // A and Sized: types of the schema with a name that the generated code could have for itself
        fn a(&mut self, _: &mut so_actions::Thing, p: so_actions::A) -> so_actions::Answer {
            p.later()
        }
        fn sized(&mut self, _: &mut so_actions::Thing, p: so_actions::Sized) -> so_actions::Answer {
            p.ok()
        }
    }
    let mut liga: Box<dyn so_actions::Actions> = Box::new(Liga(0));
    let mut thing = so_actions::begin(1).unwrap();
    ask(0xE1, "00", OPERATOR);
    thing.loop_for(&mut *liga, NOW);
    assert_eq!(reply(), "e200");
}

/// tests/thing/listas.cpp, in Rust.
struct Listas {
    soma: i32,
    mudou: Vec<u8>,
}

impl listas::Actions for Listas {
    fn ordenar(&mut self, _: &mut listas::Thing, p: listas::Ordenar) -> listas::Answer {
        if p.ids.is_empty() {
            return p.faltam();
        }
        self.soma = p.ids.iter().fold(0, |n, x| 10 * n + i32::from(x.id));
        if let Some(par) = p.par {
            self.soma += 1000 * i32::from(par[1].x) + i32::from(par[0].x);
        }
        if let Some([a, b]) = p.nomes {
            assert!(a.nome == "a" && a.vezes.get().is_none() && b.nome == "bc" && b.vezes.get() == Some(9));
        }
        p.ok()
    }

    fn ler(&mut self, _: &mut listas::Thing, p: listas::Ler) -> listas::Answer {
        if p.de == 1 {
            return p.later();
        }
        // a list of the program's own, and what is not said of it has no value
        let mut itens = devui::thing::List::<listas::LerItensItem, 12>::EMPTY;
        if let Some(x) = itens.add() {
            x.titulo.set("um");
            x.grau = 2.5;
        }
        itens.add();
        p.ok(listas::LerReturns { total: 40, itens: &itens, extremos: &[listas::LerExtremosItem { grau: 1.0 }] })
    }

    fn set(&mut self, thing: &mut listas::Thing, novo: listas::Set) -> listas::Answer {
        if novo.casa.luzes[1].nivel > 60 && thing.casa.luzes[1].nivel == 0 {
            return novo.invalid();
        }
        novo.ok()
    }

    fn changed(&mut self, thing: &mut listas::Thing) {
        self.mudou = thing.casa.luzes.iter().map(|x| x.nivel).collect();
        if let Some(a) = thing.alarmes.find_mut(7) {
            a.volume.set(1); // a function changes them too
        }
    }
}

fn no_lists(thing: &mut listas::Thing) {
    thing.casa.luzes = Default::default();
    thing.alarmes.clear();
    thing.tags.clear();
    thing.leituras.clear();
    thing.modo = listas::Modo::Fraco;
}

#[test]
fn a_list_of_a_fixed_size_is_an_array() {
    let _g = alone();
    let mut thing = listas::begin(1).unwrap();
    assert!(thing.casa.luzes.len() == 3 && thing.casa.luzes[2].alvo.is_nan()); // no value yet
    thing.casa.luzes[1].nivel = 70;
    thing.casa.luzes[1].modo = listas::Modo::Forte; // the type of the field `modo`, whose values are the same
    thing.modo = thing.casa.luzes[1].modo;
    assert_eq!((thing.casa.luzes.iter().map(|x| u32::from(x.nivel)).sum::<u32>(), thing.modo), (70, listas::Modo::Forte));
    for x in &mut thing.casa.luzes {
        x.nome.set("oi");
    }
    assert!(thing.casa.luzes.iter().all(|x| x.nome == "oi"));
    thing.casa.luzes[1] = Default::default();
    assert_eq!(thing.casa.luzes[1].nivel, 0);
    thing.casa.luzes[1] = listas::CasaLuzesItem { nivel: 5, nome: "abcdefg".into(), ..Default::default() };
    assert_eq!((thing.casa.luzes[1].nivel, thing.casa.luzes[1].nome.as_str()), (5, "abcde"));
    no_lists(&mut thing);
}

#[test]
fn a_list_that_grows() {
    let _g = alone();
    let mut thing = listas::begin(1).unwrap();
    let l = &mut thing.alarmes;
    assert!(l.is_empty() && !l.is_full() && l.find(7).is_none() && !l.remove(7) && !l.remove_at(0));
    let a = l.add().unwrap();
    assert!(a.peso.is_nan() && a.id == 0 && a.volume.get().is_none());
    a.id = 7;
    a.texto.set("sete");
    a.peso = 1.5;
    a.volume = 30.into();
    assert_eq!((l.len(), l[0].volume.get()), (1, Some(30)));
    l[0].volume.set(None);
    assert_eq!(l[0].volume.get(), None);
    assert!(l.push(listas::AlarmesItem { id: 8, default: true, texto: "oito".into(), ..Default::default() }).is_some());
    assert!(l.push(listas::AlarmesItem { id: 65535, ..Default::default() }).is_some());
    assert!(l.is_full() && l.add().is_none() && l.push(Default::default()).is_none() && l.len() == 3);
    assert_eq!(l.find(8).map(|x| x.texto.as_str()), Some("oito"));
    l.find_mut(8).unwrap().peso = 2.5;
    assert_eq!((l[1].peso, l.iter().map(|x| x.id).collect::<Vec<_>>()), (2.5, vec![7, 8, 65535]));
    for x in &mut *l {
        x.default = true;
    }
    for x in &*l {
        assert!(x.default);
    }
    assert!(l.remove(7) && l.len() == 2 && l[0].id == 8 && l[1].id == 65535 && l.find(7).is_none());
    assert!(l.add().is_some_and(|x| x.id == 0 && !x.default)); // nothing stays of who was there
    assert!(l.remove_at(2) && !l.remove_at(2) && l.remove_at(1) && l.len() == 1 && l[0].id == 8);
    let copy = *l;
    l[0].id = 9;
    assert!(copy != *l && copy[0].id == 8 && format!("{copy:?}").starts_with("[AlarmesItem { id: 8, default: true, texto: \"oito\""));
    l.clear();
    assert!(l.is_empty() && l.find(9).is_none() && *l == Default::default());

    thing.tags.push(listas::TagsItem { id: "ab".into() });
    thing.tags.push(listas::TagsItem { id: "cd".into() });
    assert!(thing.tags.find("cd").is_some() && thing.tags.remove("ab") && thing.tags[0].id == "cd");
    thing.leituras.push(listas::LeiturasItem { v: 2.5 }); // an item with no id has the rest
    assert!(thing.leituras[0].v == 2.5 && thing.leituras.remove_at(0));
    no_lists(&mut thing);
}

#[test]
fn the_lists_go_to_the_pages() {
    let _g = alone();
    let mut p = Listas { soma: 0, mudou: vec![] };
    let mut thing = listas::begin(1).unwrap();
    ask(0xE1, "000000", OPERATOR); // a page is open: without one the screen waits
    thing.loop_for(&mut p, NOW);
    state();
    thing.casa.luzes[2].nivel = 9;
    thing.loop_for(&mut p, NOW);
    assert_eq!(state(), concat!("02", "01", "02", "09", "00", "0080", "00")); // only the one that changed, by its position
    for id in ["ab", "cd"] {
        thing.tags.push(listas::TagsItem { id: id.into() });
    }
    thing.loop_for(&mut p, NOW);
    assert_eq!(state(), concat!("10", "02", "ff", "026162", "026364"));
    thing.tags.remove_at(1);
    thing.loop_for(&mut p, NOW);
    assert_eq!(state(), concat!("10", "01", "00")); // it only got shorter
    let a = thing.alarmes.add().unwrap();
    a.id = 7;
    a.volume.set(30);
    thing.loop_for(&mut p, NOW);
    let whole = state(); // it is `urgent`
    assert!(whole.ends_with(concat!("00", "01", "01", "0700", "00", "00", "00000080", "1e", "01", "026162", "00")), "{whole}");
    no_lists(&mut thing);
}

#[test]
fn the_lists_in_the_requests() {
    let _g = alone();
    let mut p = Listas { soma: 0, mudou: vec![] };
    let mut thing = listas::begin(1).unwrap();
    let said = |thing: &mut listas::Thing, p: &mut Listas, kind: u8, body: &str, who: (u8, u8)| {
        ask(kind, body, who);
        thing.loop_for(p, NOW);
        reply()
    };
    assert_eq!(said(&mut thing, &mut p, 0xE1, "00000205000700", OPERATOR), "e200");
    assert_eq!(p.soma, 57);
    assert_eq!(said(&mut thing, &mut p, 0xE1, concat!("00", "03", "01", "0300", "fe05", "02", "00", "0161", "01", "026263", "0900"), OPERATOR), "e200");
    assert_eq!(p.soma, 3 + 5000 - 2);
    assert_eq!(said(&mut thing, &mut p, 0xE1, "000000", OPERATOR), "e20100");
    assert_eq!(said(&mut thing, &mut p, 0xE1, "00000501000100010001000100", OPERATOR), "e202ff"); // one more than the list takes
    assert_eq!(said(&mut thing, &mut p, 0xE1, "0000010000", OPERATOR), "e20200"); // out of the item's range

    // the returns are too big for the stack of a board
    assert_eq!(unsafe { cloud_borrowed }, 0);
    let two = concat!("e200", "28", "02", "02756d1900", "000080", "0000803f", "0000c07f");
    assert_eq!(said(&mut thing, &mut p, 0xE1, "0100", OPERATOR), two);
    assert_eq!(unsafe { cloud_borrowed }, 1);
    unsafe { cloud_no_memory = true };
    assert_eq!(said(&mut thing, &mut p, 0xE1, "0100", OPERATOR), "e205");
    assert!(!thing.done.ler.ok(Default::default()));
    unsafe { cloud_no_memory = false };
    assert_eq!(said(&mut thing, &mut p, 0xE1, "0101", OPERATOR), "");
    let many = [listas::LerItensItem { titulo: "x".into(), grau: 1.0 }; 13]; // the thirteenth does not fit, and is cut
    assert!(thing.done.ler.ok(listas::LerReturns { total: 0, itens: &many, extremos: &[] }));
    assert_eq!(reply(), format!("e200{}{}{}", "000c", "01780a00".repeat(12), "0000c07f0000c07f"));

    let mut cor = listas::MostrarCoresItem::default();
    cor.cor.set([1, 2]);
    assert!(thing.ui.mostrar(listas::MostrarParams { cores: &[Default::default(), cor] }));
    assert_eq!(sent(), "02000002000102");

    // two of `luzes`: of the 0, nivel and nome; of the 2, alvo, with no value
    thing.casa.luzes[2].alvo = 9.0;
    assert_eq!(said(&mut thing, &mut p, 0xE0, concat!("01", "02", "00", "09", "32", "026f69", "02", "04", "0080"), OPERATOR), "e200");
    assert!(thing.casa.luzes[0].nivel == 50 && thing.casa.luzes[0].nome == "oi" && thing.casa.luzes[2].alvo.is_nan());
    assert_eq!((said(&mut thing, &mut p, 0xE0, "010101013d", OPERATOR).as_str(), thing.casa.luzes[1].nivel), ("e202ff", 0));
    thing.alarmes.add().unwrap().id = 7;
    assert_eq!((said(&mut thing, &mut p, 0xE0, "010101013c", OPERATOR).as_str(), thing.casa.luzes[1].nivel), ("e200", 60));
    assert_eq!((p.mudou.as_slice(), thing.alarmes[0].volume.get()), (&[50, 60, 0][..], Some(1)));
    assert_eq!(said(&mut thing, &mut p, 0xE0, "010103013c", OPERATOR), "e202ff"); // there is no fourth
    assert_eq!(said(&mut thing, &mut p, 0xE0, "0101010165", OPERATOR), "e20200"); // nivel 101
    assert_eq!(said(&mut thing, &mut p, 0xE0, "0101010105", (3, 1)), "e206"); // a reader
    no_lists(&mut thing);
}

#[test]
fn the_tables_are_the_ones_of_the_c() {
    let _g = alone();
    macro_rules! same {
        ($($schema:ident, $tables:ident;)*) => { $({
            extern "C" {
                fn $tables(c: *const devui_thing_contract_t) -> i32;
            }
            let thing = $schema::begin(1).unwrap();
            assert_eq!(unsafe { $tables(cloud_contract) }, 0, "{}: the line of c/tables.c, and the position", stringify!($schema));
            drop(thing);
        })* };
    }
    same! {
        casa, casa_tables; tipos, tipos_tables; listas, listas_tables;
        so_estado, so_estado_tables; so_set, so_set_tables; so_actions, so_actions_tables;
    }
}

#[test]
fn the_layouts_are_of_the_c() {
    let _g = alone();
    macro_rules! of {
        ($($t:ty, $last:ident;)*) => { vec![$(size_of::<$t>(), offset_of!($t, $last)),*] };
    }
    let rust = of! {
        devui_contract_field_t, flags; devui_contract_rates_t, history_live; devui_contract_t, history_size;
        devui_schema_value_t, from; devui_schema_list_t, items; devui_schema_action_t, flags;
        devui_schema_codec_t, write; devui_schema_t, history_only;
        devui_schema_once_t, seen; devui_thing_who_t, who; devui_thing_later_t, result;
        devui_thing_call_t, reply_len; devui_thing_def_t, reader; devui_thing_contract_t, def;
        devui_countdown_t, end; devui_countup_t, since; devui_thing_options, config;
    };
    unsafe {
        assert_eq!(layout_of_sdk_count, rust.len());
        assert_eq!((&raw const layout_of_sdk).read().as_slice(), rust);
    }
}
