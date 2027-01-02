fn main() {
    println!("cargo:rerun-if-changed=../service/camera.c");
    println!("cargo:rerun-if-changed=../service/camera.h");
    cc::Build::new().file("../service/camera.c").std("c11").warnings(true).extra_warnings(true).compile("camera");
}
