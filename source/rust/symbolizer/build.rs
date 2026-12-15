fn main() -> Result<(), Box<dyn std::error::Error>> {
    let proto_dir = "../../proto";
    let proto_file = "pprof/profile.proto";

    println!("cargo:rerun-if-changed={}", proto_dir);
    println!("cargo:rerun-if-changed=build.rs");

    prost_build::Config::new()
        .out_dir("src/lib/usecases/pprof/gen")
        .compile_protos(&[format!("{}/{}", proto_dir, proto_file)], &[proto_dir])?;
    Ok(())
}
