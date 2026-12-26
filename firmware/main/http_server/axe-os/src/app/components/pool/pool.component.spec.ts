import { FormBuilder } from '@angular/forms';
import { of, throwError } from 'rxjs';
import { PoolComponent } from './pool.component';
import { LoadingService } from '../../services/loading.service';

describe('PoolComponent integrity', () => {
  let component: PoolComponent;
  let fb: FormBuilder;
  let warn: jasmine.Spy;
  beforeEach(() => {
    fb = new FormBuilder();
    warn = jasmine.createSpy();
    component = new PoolComponent(fb, {} as any, {} as any, { warning: warn, error: jasmine.createSpy() } as any, new LoadingService());
    component.form = fb.group({
      pools: fb.array([fb.group({id: 2, stratumURL: 'old.example', stratumPort: 3333, stratumTLS: 2,
        stratumCert: 'certificate', stratumProtocol: 'SV1', stratumV2RequireAuth: false, stratumV2AuthorityPubkey: ''})]),
      primaryPoolIndex: 0, secondaryPoolIndex: 1
    });
  });
  it('preserves custom trust when host changes or TLS URI is pasted', () => {
    const group = component.poolsArray.at(0);
    group.get('stratumURL')!.setValue('new.example:443');
    component.onUrlChange(0);
    expect(group.get('stratumTLS')!.value).toBe(2);
    expect(group.get('stratumPort')!.value).toBe(443);
    group.get('stratumURL')!.setValue('stratum+tls://third.example');
    component.onUrlChange(0);
    expect(group.get('stratumTLS')!.value).toBe(2);
    group.get('stratumURL')!.setValue('stratum+tcp://third.example');
    component.onUrlChange(0);
    expect(group.get('stratumTLS')!.value).toBe(2);
    expect(warn).toHaveBeenCalled();
  });
  it('rejects require-auth SV2 configuration without authority key', () => {
    const group = component.poolsArray.at(0);
    component.setupTlsValidationForIndex(0);
    group.patchValue({stratumProtocol: 'SV2', stratumV2RequireAuth: true});
    expect(group.hasError('missingAuthorityKey')).toBeTrue();
    group.patchValue({stratumV2AuthorityPubkey: 'valid-format-placeholder'});
    expect(group.hasError('missingAuthorityKey')).toBeFalse();
  });
  it('cancels a pending deletion when its pool id is reused', () => {
    component.poolsArray.clear();
    (component as any).pendingDeletePoolIds = [0, 2];
    component.addPool();
    expect(component.poolsArray.at(0).get('id')!.value).toBe(0);
    expect((component as any).pendingDeletePoolIds).toEqual([2]);
  });
});
