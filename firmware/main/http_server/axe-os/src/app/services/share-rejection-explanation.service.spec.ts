import { TestBed } from '@angular/core/testing';
import { ShareRejectionExplanationService } from './share-rejection-explanation.service';
import shareRejectionExplanations from '../../assets/share-rejection-explanations.json';

describe('ShareRejectionExplanationService', () => {
  let service: ShareRejectionExplanationService;

  beforeEach(() => {
    TestBed.configureTestingModule({});
    service = TestBed.inject(ShareRejectionExplanationService);
  });

  it('should return explanations for known keys from JSON', () => {
    const merged = Object.assign({}, ...(shareRejectionExplanations as Array<Record<string, string | undefined>>));

    // Filter out undefineds during Map creation
    const filteredEntries = Object.entries(merged).filter(
      ([, value]) => typeof value === 'string'
    ) as [string, string][];
    
    const explanationMap = new Map<string, string>(filteredEntries);    
    for (const [key, expectedValue] of explanationMap) {
      expect(service.getExplanation(key)).withContext(`Key: ${key}`).toBe(expectedValue);
    }
  });

  it('normalizes known aliases and preserves all other reasons', () => {
    for (const reason of ['sstale sshares', ' SSTale SShares ', 'stale', 'Stale Shares', 'stale-share']) {
      expect(service.getLabel(reason)).toBe('Stale shares');
      expect(service.getExplanation(reason)).toBe(service.getExplanation('stale'));
    }
    expect(service.getLabel('duplicate share')).toBe('duplicate share');
    expect(service.getLabel('unexpected sstale sshares code')).toBe('unexpected sstale sshares code');
    expect(service.getLabel('')).toBe('');
  });

  it('should return null for unknown key', () => {
    expect(service.getExplanation('This key does not exist')).toBeNull();
  });
});