//! Download a real release: `fetch <latest|nightly> <data dir>`. Prints the path of the checked zip.
use f5setup_core::{fetch, AppDirs};

fn main() {
    let a: Vec<String> = std::env::args().collect();
    let channel = if a[1] == "nightly" { fetch::Channel::Nightly } else { fetch::Channel::Latest };
    let app = AppDirs::new(&a[2]);
    let offer = fetch::look_up(&app, channel, &mut |_| true).expect("look up");
    eprintln!("{} {} {} bytes, sha256 {}, already here: {}", offer.name, offer.date, offer.size, offer.sha256, offer.file.is_some());
    let t = std::time::Instant::now();
    let p = fetch::download(&app, &offer, &mut |_| true).expect("download");
    eprintln!("ready in {:.1}s", t.elapsed().as_secs_f32());
    println!("{}", p.display());
}
