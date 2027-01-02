fn main() {
    let films = "../../web";
    println!("cargo:rerun-if-changed=film.c");
    println!("cargo:rerun-if-changed=film.h");
    println!("cargo:rerun-if-changed={films}/film-scale.c");
    println!("cargo:rerun-if-changed={films}/film-scale.h");
    cc::Build::new().file("film.c").file(format!("{films}/film-scale.c")).include(films).std("c11").opt_level(2).warnings(true).compile("film");
    println!("cargo:rustc-link-lib=m");
}
