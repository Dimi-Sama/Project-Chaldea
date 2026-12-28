//! What the game's thread knows of its queries without asking the device. The game asks, for each image, whether queries of
//! earlier images are done; the synchronous answer waits for every queued command. At the end of an image the queue is empty:
//! what each query answers then is noted here, and OpenGL lets a query that has not been noted be "not there yet".
use super::passes::gl;
use std::collections::HashMap;

#[derive(Clone, Copy, Debug, PartialEq)]
enum State {
    Ready(u64),
    /// Not there at the end of the last image, or begun since. The second question of the same image is for the device:
    /// a game that waits for the answer gets it.
    Pending { asked: bool },
}
#[derive(Default)]
pub struct Answers {
    of: HashMap<u32, State>,
    /// The end of an image was seen.
    on: bool,
}
impl Answers {
    /// The end of an image: every query that was begun, with its result if it is there.
    pub fn image(&mut self, queries: impl Iterator<Item = (u32, Option<u64>)>) {
        self.on = true;
        self.of.clear();
        self.of.extend(queries.map(|(name, result)| (name, result.map_or(State::Pending { asked: false }, State::Ready))));
    }
    /// The game uses the query again.
    pub fn begun(&mut self, name: u32) {
        if self.on {
            self.of.insert(name, State::Pending { asked: false });
        }
    }
    pub fn forget(&mut self) {
        self.of.clear();
    }
    /// What the game is told; none: the device has to be asked.
    pub fn ask(&mut self, name: u32, what: u32) -> Option<u64> {
        match (self.of.get_mut(&name)?, what) {
            (State::Ready(result), gl::QUERY_RESULT | gl::QUERY_RESULT_NO_WAIT) => Some(*result),
            (State::Ready(_), gl::QUERY_RESULT_AVAILABLE) => Some(1),
            (State::Pending { asked }, gl::QUERY_RESULT_AVAILABLE) if !*asked => {
                *asked = true;
                Some(0)
            }
            _ => None,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    const THERE: u32 = gl::QUERY_RESULT_AVAILABLE;

    #[test]
    fn nothing_is_said_before_an_image() {
        let mut a = Answers::default();
        a.begun(3);
        assert_eq!([a.ask(3, THERE), a.ask(3, gl::QUERY_RESULT)], [None; 2]);
    }
    #[test]
    fn a_result_is_told_until_the_query_begins_again() {
        let mut a = Answers::default();
        a.image([(3, Some(70)), (4, None)].into_iter());
        assert_eq!([THERE, gl::QUERY_RESULT, gl::QUERY_RESULT_NO_WAIT, THERE, 1].map(|what| a.ask(3, what)), [Some(1), Some(70), Some(70), Some(1), None]);
        a.begun(3);
        assert_eq!([gl::QUERY_RESULT, THERE, THERE, gl::QUERY_RESULT].map(|what| a.ask(3, what)), [None, Some(0), None, None]);
        assert_eq!(a.ask(9, THERE), None);
    }
    #[test]
    fn who_waits_reaches_the_device() {
        let mut a = Answers::default();
        for _ in 0..2 {
            a.image([(4, None)].into_iter());
            assert_eq!([THERE, THERE, THERE].map(|what| a.ask(4, what)), [Some(0), None, None]);
        }
        a.image([(4, Some(0))].into_iter());
        assert_eq!([THERE, gl::QUERY_RESULT].map(|what| a.ask(4, what)), [Some(1), Some(0)]);
        a.image([(5, None)].into_iter());
        assert_eq!([4, 5].map(|name| a.ask(name, THERE)), [None, Some(0)]);
        a.image([(4, Some(0))].into_iter());
        a.forget();
        assert_eq!(a.ask(4, THERE), None);
    }
}
