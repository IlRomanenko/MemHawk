use memhawk_core::localizer::{LocalizedFrameId, LocalizedName};
use rustc_hash::FxHashMap;

use super::wire;

const SAMPLE_TYPES: [(&str, &str); 4] = [
    ("alloc_objects", "count"),
    ("alloc_space", "bytes"),
    ("inuse_objects", "count"),
    ("inuse_space", "bytes"),
];

pub(super) struct ProfileBuilder {
    profile: wire::Profile,
    strings: FxHashMap<String, i64>,
    locations: FxHashMap<LocalizedFrameId, u64>,
}

impl ProfileBuilder {
    pub(super) fn new(time_nanos: i64, sampling_interval: u32) -> Self {
        let mut builder = Self {
            profile: wire::Profile {
                string_table: vec![String::new()],
                time_nanos,
                ..Default::default()
            },
            strings: FxHashMap::default(),
            locations: FxHashMap::default(),
        };
        for (ty, unit) in SAMPLE_TYPES {
            let sample_type = builder.value_type(ty, unit);
            builder.profile.sample_type.push(sample_type);
        }
        builder.profile.default_sample_type = builder.string("inuse_space");
        if sampling_interval != 0 {
            builder.profile.period_type = Some(builder.value_type("space", "bytes"));
            builder.profile.period = i64::from(sampling_interval);
            let comment = builder.string("MemHawk sampling estimates from the capture");
            builder.profile.comment.push(comment);
        }
        builder
    }

    fn string(&mut self, value: &str) -> i64 {
        if value.is_empty() {
            return 0;
        }
        if let Some(&index) = self.strings.get(value) {
            return index;
        }
        let index = self.profile.string_table.len() as i64;
        self.strings.insert(value.to_owned(), index);
        self.profile.string_table.push(value.to_owned());
        index
    }

    fn value_type(&mut self, ty: &str, unit: &str) -> wire::ValueType {
        wire::ValueType {
            r#type: self.string(ty),
            unit: self.string(unit),
        }
    }

    pub(super) fn location(&mut self, frame_id: LocalizedFrameId, name: &LocalizedName) -> u64 {
        if let Some(&id) = self.locations.get(&frame_id) {
            return id;
        }
        let id = self.profile.location.len() as u64 + 1;
        let (file, line) = name.location.rsplit_once(':').unwrap_or(("", ""));
        let filename = self.string(if file == "?" { "" } else { file });
        let name_index = self.string(&name.name);
        self.profile.function.push(wire::Function {
            id,
            name: name_index,
            filename,
            ..Default::default()
        });
        self.profile.location.push(wire::Location {
            id,
            line: vec![wire::Line {
                function_id: id,
                line: line.parse().unwrap_or_default(),
                ..Default::default()
            }],
            ..Default::default()
        });
        self.locations.insert(frame_id, id);
        id
    }

    pub(super) fn push_sample(&mut self, sample: wire::Sample) {
        self.profile.sample.push(sample);
    }

    pub(super) fn finish(self) -> wire::Profile {
        self.profile
    }
}

#[cfg(test)]
mod tests;
