import { Subject } from 'rxjs';
import { TestBed } from '@angular/core/testing';

import { LoadingService } from './loading.service';

describe('LoadingService', () => {
  let service: LoadingService;

  beforeEach(() => {
    TestBed.configureTestingModule({});
    service = TestBed.inject(LoadingService);
  });

  it('should be created', () => {
    expect(service).toBeTruthy();
  });
  it('holds concurrent locks until the last subscription ends', () => {
    const a = new Subject<void>();
    const b = new Subject<void>();
    const sa = a.pipe(service.lockUIUntilComplete()).subscribe();
    const sb = b.pipe(service.lockUIUntilComplete()).subscribe();
    expect(service.loading$.value).toBeTrue();
    sa.unsubscribe();
    expect(service.loading$.value).toBeTrue();
    sb.unsubscribe();
    expect(service.loading$.value).toBeFalse();
  });
});
