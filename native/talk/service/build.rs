fn main() {
    for key in ["TELEGRAM_API_ID", "TELEGRAM_API_HASH"] { println!("cargo:rerun-if-env-changed={key}"); }
    let films = "../../web";
    println!("cargo:rerun-if-changed=film.c");
    println!("cargo:rerun-if-changed=film.h");
    println!("cargo:rerun-if-changed=make.c");
    println!("cargo:rerun-if-changed=make.h");
    println!("cargo:rerun-if-changed=camera.c");
    println!("cargo:rerun-if-changed=camera.h");
    println!("cargo:rerun-if-changed={films}/film-scale.c");
    println!("cargo:rerun-if-changed={films}/film-scale.h");
    cc::Build::new().file("film.c").file(format!("{films}/film-scale.c")).include(films).std("c11").opt_level(2).warnings(true).compile("film");
    cc::Build::new().file("make.c").file("camera.c").std("c11").warnings(true).compile("make");
    for l in ["x264", "vo-aacenc", "m"] { println!("cargo:rustc-link-lib={l}"); }
}
