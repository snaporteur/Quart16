//! Several errors in one: a pass goes on with the next file or element after an error, and
//! reports all of them at its end.

use std::fmt;

use anyhow::{Error, Result};

/// Errors found side by side.
#[derive(Debug)]
pub struct Many(Vec<Error>);

impl fmt::Display for Many {
    fn fmt(&self, f: &mut fmt::Formatter) -> fmt::Result {
        let all: Vec<String> = self.0.iter().map(|e| format!("{e:#}")).collect();
        f.write_str(&all.join("\n"))
    }
}

impl std::error::Error for Many {}

/// The errors of a pass.
#[derive(Debug, Default)]
pub struct Errors(Vec<Error>);

impl Errors {
    /// The value of a result; its error is kept.
    pub fn take<T>(&mut self, r: Result<T>) -> Option<T> {
        r.map_err(|e| self.0.push(e)).ok()
    }

    /// An error when there is one at least. A single one stays itself.
    pub fn finish(&mut self) -> Result<()> {
        match self.0.len() {
            0 => Ok(()),
            1 => Err(self.0.remove(0)),
            _ => Err(Error::new(Many(std::mem::take(&mut self.0)))),
        }
    }
}

/// The text of every error in `e`, each with its contexts.
pub fn list(e: &Error) -> Vec<String> {
    let mut before: Vec<String> = Vec::new();
    for cause in e.chain() {
        if let Some(many) = cause.downcast_ref::<Many>() {
            let all = many.0.iter().flat_map(list);
            return all.map(|t| [&before[..], &[t]].concat().join(": ")).collect();
        }
        before.push(cause.to_string());
    }
    vec![before.join(": ")]
}

#[cfg(test)]
mod tests {
    use super::*;
    use anyhow::{Context, anyhow};

    #[test]
    fn every_error_is_listed_with_its_contexts() {
        let mut inner = Errors::default();
        assert_eq!(inner.take(Ok(3)), Some(3));
        for n in ["a", "b"] {
            assert!(inner.take::<()>(Err(anyhow!("bad").context(n))).is_none());
        }
        let mut all = Errors::default();
        all.take(inner.finish().context("scene x"));
        all.take::<()>(Err(anyhow!("alone")));
        let e = all.finish().context("project").unwrap_err();
        assert_eq!(
            list(&e),
            ["project: scene x: a: bad", "project: scene x: b: bad", "project: alone"]
        );
        let mut one = Errors::default();
        one.take::<()>(Err(anyhow!("alone")));
        assert_eq!(list(&one.finish().unwrap_err()), ["alone"]);
        assert!(one.finish().is_ok());
    }
}
