import { ANSIPipe } from './ansi.pipe';

describe('ANSIPipe', () => {
  it('create an instance', () => {
    const pipe = new ANSIPipe();
    expect(pipe).toBeTruthy();
  });
  it('preserves ordinary logs and strips ANSI formatting', () => {
    const pipe = new ANSIPipe();
    expect(pipe.transform('plain line')).toBe('plain line');
    expect(pipe.transform('\x1b[31merror\x1b[0m')).toBe('error');
  });
});
