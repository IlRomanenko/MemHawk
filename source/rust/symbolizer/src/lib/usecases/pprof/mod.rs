mod builder;
mod heap;
mod options;
mod run;

mod wire {
    // Include the generated files
    include!(concat!("gen/perftools.profiles.rs"));
}

pub use options::Options;
pub use run::export;

#[cfg(test)]
mod tests;
